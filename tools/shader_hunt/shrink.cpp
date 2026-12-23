#include "shrink.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <utility>

namespace hunt {

namespace {

constexpr uint32_t kMaxTries = 3000;

// what became of one idea
enum class Change : uint8_t { None, Made, NoMore };

using ChangeFn = Change (*)(Program& program, uint32_t position);

struct ExprSlot {
    Expr* expr = nullptr;
    bool startsVariable = false;
};

void findExprs(Expr& expr, std::vector<ExprSlot>* out, bool startsVariable = false) {
    out->push_back({&expr, startsVariable});
    for (Expr& arg : expr.args) findExprs(arg, out);
}

// something that's written to has to stay, but what it's indexed with doesn't
void findIndices(Expr& place, std::vector<ExprSlot>* out) {
    if (place.args.empty()) return;
    findIndices(place.args[0], out);
    if (place.kind == ExprKind::Index) findExprs(place.args[1], out);
}

void findExprs(const Program& program, Block& block, std::vector<ExprSlot>* out) {
    for (Stmt& stmt : block) {
        for (size_t i = 0; i < stmt.exprs.size(); ++i) {
            Expr& expr = stmt.exprs[i];
            if (stmt.kind == StmtKind::Assign && i == 0) {
                findIndices(expr, out);
            } else if (expr.kind == ExprKind::Call && program.functions[expr.value].changesFirst) {
                out->push_back({&expr, true});
                findIndices(expr.args[0], out);
                for (size_t k = 1; k < expr.args.size(); ++k) findExprs(expr.args[k], out);
            } else {
                findExprs(expr, out, stmt.kind == StmtKind::Declare);
            }
        }
        findExprs(program, stmt.body, out);
        findExprs(program, stmt.other, out);
    }
}

std::vector<ExprSlot> allExprs(Program& program) {
    std::vector<ExprSlot> out;
    for (Function& function : program.functions) findExprs(program, function.body, &out);
    return out;
}

void findBlocks(Block& block, std::vector<Block*>* out) {
    out->push_back(&block);
    for (Stmt& stmt : block) {
        findBlocks(stmt.body, out);
        findBlocks(stmt.other, out);
    }
}

std::vector<Block*> allBlocks(Program& program) {
    std::vector<Block*> out;
    // main is last, and has the most to lose
    for (auto it = program.functions.rbegin(); it != program.functions.rend(); ++it) {
        findBlocks(it->body, &out);
    }
    return out;
}

// the statement at a position, counting through every block
bool findStatement(Program& program, uint32_t position, Block** block, size_t* index) {
    for (Block* item : allBlocks(program)) {
        if (position < item->size()) {
            *block = item;
            *index = position;
            return true;
        }
        position -= static_cast<uint32_t>(item->size());
    }
    return false;
}

template <uint32_t Count>
Change removeStatements(Program& program, uint32_t position) {
    for (Block* block : allBlocks(program)) {
        const size_t runs = (block->size() + Count - 1) / Count;
        if (position >= runs) {
            position -= static_cast<uint32_t>(runs);
            continue;
        }
        const auto from = block->begin() + ptrdiff_t{position} * Count;
        const auto left = static_cast<size_t>(block->end() - from);
        block->erase(from, from + static_cast<ptrdiff_t>(std::min<size_t>(Count, left)));
        return Change::Made;
    }
    return Change::NoMore;
}

// puts what's inside a statement in its place
Change unwrap(Program& program, uint32_t position) {
    Block* block = nullptr;
    size_t index = 0;
    if (!findStatement(program, position / 2, &block, &index)) return Change::NoMore;
    Stmt& stmt = (*block)[index];
    Block inside = position % 2 == 0 ? std::move(stmt.body) : std::move(stmt.other);
    if (inside.empty()) return Change::None;
    if (stmt.kind == StmtKind::Switch) inside = Block(std::move(inside[0].body));
    if (stmt.kind == StmtKind::Case) return Change::None;
    const auto at = block->erase(block->begin() + static_cast<ptrdiff_t>(index));
    block->insert(at, std::make_move_iterator(inside.begin()),
                  std::make_move_iterator(inside.end()));
    return Change::Made;
}

Change simplifyStatement(Program& program, uint32_t position) {
    constexpr uint32_t kIdeas = 5;
    Block* block = nullptr;
    size_t index = 0;
    if (!findStatement(program, position / kIdeas, &block, &index)) return Change::NoMore;
    Stmt& stmt = (*block)[index];
    const bool loops = stmt.kind == StmtKind::For || stmt.kind == StmtKind::While ||
                       stmt.kind == StmtKind::DoWhile;
    switch (position % kIdeas) {
        case 0:
            if (!loops || stmt.count == 1) return Change::None;
            stmt.count = 1;
            break;
        case 1:
            if (!loops || stmt.count <= 2) return Change::None;
            --stmt.count;
            break;
        case 2:
            if (!loops || stmt.exprs.empty()) return Change::None;
            stmt.exprs.clear();
            break;
        case 3:
            if (stmt.kind != StmtKind::Case || stmt.labels.size() < 2) return Change::None;
            stmt.labels.pop_back();
            break;
        default:
            if (stmt.op == Op::None) return Change::None;
            stmt.op = Op::None;
            break;
    }
    return Change::Made;
}

Expr plainLiteral(const Program& program, uint32_t type, uint32_t value) {
    const Type& info = program.types[type];
    Expr expr;
    expr.type = plainType(info.scalar);
    expr.value = value;
    if (info.count == 1) return expr;
    Expr filled;
    filled.kind = ExprKind::Construct;
    filled.type = type;
    filled.args.push_back(std::move(expr));
    return filled;
}

Change simplifyExpr(Program& program, uint32_t position) {
    constexpr uint32_t kIdeas = 6;
    const std::vector<ExprSlot> slots = allExprs(program);
    if (position / kIdeas >= slots.size()) return Change::NoMore;
    const ExprSlot& slot = slots[position / kIdeas];
    Expr& expr = *slot.expr;
    const uint32_t idea = position % kIdeas;
    if (idea < 2) {
        if (!isPlain(expr.type)) {
            // only a new variable can be {}
            if (idea != 0 || (!slot.startsVariable && expr.kind != ExprKind::Construct)) {
                return Change::None;
            }
            if (expr.kind == ExprKind::Construct && expr.args.empty()) return Change::None;
            expr.kind = ExprKind::Construct;
            expr.args.clear();
            return Change::Made;
        }
        if (expr.kind == ExprKind::Literal && expr.value <= idea) return Change::None;
        expr = plainLiteral(program, expr.type, idea);
        return Change::Made;
    }
    // or one of the values it was made from
    const uint32_t arg = idea - 2;
    if (arg >= expr.args.size() || expr.args[arg].type != expr.type) return Change::None;
    Expr inner = std::move(expr.args[arg]);
    expr = std::move(inner);
    return Change::Made;
}

Change simplifyFunction(Program& program, uint32_t position) {
    if (position / 2 >= program.functions.size()) return Change::NoMore;
    Function& function = program.functions[position / 2];
    bool& flag = position % 2 == 0 ? function.method : function.changesFirst;
    if (!flag) return Change::None;
    flag = false;
    return Change::Made;
}

void forEachExpr(Expr& expr, const void* context, void (*fn)(Expr&, const void*)) {
    fn(expr, context);
    for (Expr& arg : expr.args) forEachExpr(arg, context, fn);
}

void forEachExpr(Block& block, const void* context, void (*fn)(Expr&, const void*)) {
    for (Stmt& stmt : block) {
        for (Expr& expr : stmt.exprs) forEachExpr(expr, context, fn);
        forEachExpr(stmt.body, context, fn);
        forEachExpr(stmt.other, context, fn);
    }
}

bool uses(const Expr& expr, uint32_t variable) {
    if (expr.kind == ExprKind::Variable && expr.value == variable) return true;
    return std::any_of(expr.args.begin(), expr.args.end(),
                       [&](const Expr& arg) { return uses(arg, variable); });
}

bool uses(const Block& block, uint32_t variable) {
    return std::any_of(block.begin(), block.end(), [&](const Stmt& stmt) {
        return std::any_of(stmt.exprs.begin(), stmt.exprs.end(),
                           [&](const Expr& expr) { return uses(expr, variable); }) ||
               uses(stmt.body, variable) || uses(stmt.other, variable);
    });
}

void renumber(Block& block, uint32_t removed) {
    for (Stmt& stmt : block) {
        if (stmt.variable > removed) --stmt.variable;
        renumber(stmt.body, removed);
        renumber(stmt.other, removed);
    }
}

struct Part {
    uint32_t owner = 0;
    uint32_t index = 0;
};

Change removeParameter(Program& program, uint32_t position) {
    Part part;
    for (Function& function : program.functions) {
        if (position >= function.parameters) {
            position -= function.parameters;
            ++part.owner;
            continue;
        }
        part.index = position;
        const bool needed = function.method || function.changesFirst;
        if ((position == 0 && needed) || uses(function.body, position)) return Change::None;
        function.variables.erase(function.variables.begin() + position);
        --function.parameters;
        renumber(function.body, position);
        forEachExpr(function.body, &part, [](Expr& expr, const void* context) {
            const uint32_t removed = static_cast<const Part*>(context)->index;
            if (expr.kind == ExprKind::Variable && expr.value > removed) --expr.value;
        });
        for (Function& caller : program.functions) {
            forEachExpr(caller.body, &part, [](Expr& expr, const void* context) {
                const Part& gone = *static_cast<const Part*>(context);
                if (expr.kind != ExprKind::Call || expr.value != gone.owner) return;
                expr.args.erase(expr.args.begin() + gone.index);
            });
        }
        return Change::Made;
    }
    return Change::NoMore;
}

struct FieldSearch {
    const Program* program = nullptr;
    Part part;
    bool* found = nullptr;
};

Change removeField(Program& program, uint32_t position) {
    FieldSearch search;
    bool found = false;
    search.program = &program;
    search.found = &found;
    for (Type& type : program.types) {
        const auto fields = static_cast<uint32_t>(type.fields.size());
        if (position >= fields) {
            position -= fields;
            ++search.part.owner;
            continue;
        }
        if (fields == 1) return Change::None;
        search.part.index = position;
        const auto look = [](Expr& expr, const void* context) {
            const auto& wanted = *static_cast<const FieldSearch*>(context);
            if (expr.kind == ExprKind::Field && expr.args[0].type == wanted.part.owner &&
                expr.value == wanted.part.index) {
                *wanted.found = true;
            }
        };
        for (Function& function : program.functions) forEachExpr(function.body, &search, look);
        if (found) return Change::None;
        const auto take = [](Expr& expr, const void* context) {
            const auto& wanted = *static_cast<const FieldSearch*>(context);
            if (expr.kind == ExprKind::Field && expr.args[0].type == wanted.part.owner &&
                expr.value > wanted.part.index) {
                --expr.value;
            }
            if (expr.kind == ExprKind::Construct && expr.type == wanted.part.owner &&
                !expr.args.empty()) {
                expr.args.erase(expr.args.begin() + wanted.part.index);
            }
        };
        for (Function& function : program.functions) forEachExpr(function.body, &search, take);
        type.fields.erase(type.fields.begin() + position);
        countWords(&program);
        return Change::Made;
    }
    return Change::NoMore;
}

constexpr ChangeFn kPasses[] = {removeStatements<16>, removeStatements<8>, removeStatements<4>,
                                removeStatements<2>,  removeStatements<1>, unwrap,
                                simplifyExpr,         simplifyStatement,   simplifyFunction,
                                removeParameter,      removeField};
constexpr auto kProgramPasses = static_cast<uint32_t>(std::size(kPasses));

// the last pass gives every thread simpler numbers
Change simplifyInput(Words& input, uint32_t failing, uint32_t position) {
    if (position == 0) {
        const auto first = input.begin() + ptrdiff_t{failing} * kInputs;
        const Words one(first, first + kInputs);
        for (size_t i = 0; i < input.size(); ++i) input[i] = one[i % kInputs];
        return Change::Made;
    }
    constexpr uint32_t kSimple[] = {0, 1, 2};
    const uint32_t word = (position - 1) / 3;
    if (word >= kInputs) return Change::NoMore;
    const uint32_t value = kSimple[(position - 1) % 3];
    if (input[word] <= value) return Change::None;
    for (size_t i = word; i < input.size(); i += kInputs) input[i] = value;
    return Change::Made;
}

// always goes down, so shrinking has to end
size_t costOf(const Shader& shader) {
    size_t cost = printProgram(shader.program).size() * 10000;
    for (size_t i = 0; i < shader.input.size(); ++i) {
        if (shader.input[i] != shader.input[i % kInputs]) cost += 10;
        cost += std::min(shader.input[i], 3u);
    }
    return cost;
}

}

Shrinker::Shrinker(Shader shader, uint32_t failing)
    : best_(std::move(shader)), bestCost_(costOf(best_)), failing_(failing) {}

bool Shrinker::next(Shader* candidate) {
    while (tried_ < kMaxTries) {
        if (pass_ > kProgramPasses) {
            if (!progress_) return false;
            progress_ = false;
            pass_ = 0;
        }
        candidate_ = best_;
        const Change change = pass_ < kProgramPasses
                                  ? kPasses[pass_](candidate_.program, position_)
                                  : simplifyInput(candidate_.input, failing_, position_);
        if (change == Change::NoMore) {
            ++pass_;
            position_ = 0;
            continue;
        }
        if (change == Change::Made && isValid(candidate_.program)) {
            candidateCost_ = costOf(candidate_);
            if (candidateCost_ < bestCost_ &&
                evaluate(candidate_.program, candidate_.input, &candidate_.expected)) {
                ++tried_;
                *candidate = candidate_;
                return true;
            }
        }
        ++position_;
    }
    return false;
}

void Shrinker::answer(bool stillFails) {
    if (!stillFails) {
        ++position_;
        return;
    }
    // whatever is at this position now is new
    best_ = std::move(candidate_);
    bestCost_ = candidateCost_;
    progress_ = true;
}

}
