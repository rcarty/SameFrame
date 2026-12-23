#include "generate.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <utility>

namespace hunt {

namespace {

constexpr uint32_t kAwkward[] = {0,          1,           2,          3,          7,
                                 8,          31,          32,         33,         255,
                                 256,        65535,       65536,      0x7ffffffe, 0x7fffffff,
                                 0x80000000, 0x80000001,  0xaaaaaaaa, 0x55555555, 0xfffffffe,
                                 0xffffffff, 0xffff0000u, 0x00ff00ff, 100,        1000};

constexpr Op kUintOps[] = {Op::Add,       Op::Subtract, Op::Multiply,  Op::Divide,
                           Op::Remainder, Op::And,      Op::Or,        Op::Xor,
                           Op::Min,       Op::Max,      Op::ShiftLeft, Op::ShiftRight};
constexpr Op kIntOps[] = {
    Op::Add,           Op::Subtract, Op::Multiply,  Op::SmallAdd,  Op::SmallSubtract,
    Op::SmallMultiply, Op::Divide,   Op::Remainder, Op::And,       Op::Or,
    Op::Xor,           Op::Min,      Op::Max,       Op::ShiftLeft, Op::ShiftRight};
constexpr Op kCompareOps[] = {Op::Less,         Op::LessEqual, Op::Greater,
                              Op::GreaterEqual, Op::Equal,     Op::NotEqual};
constexpr Op kUintUnaryOps[] = {Op::Negate,      Op::Complement,  Op::CountBits,
                                Op::ReverseBits, Op::FirstBitLow, Op::FirstBitHigh};
constexpr Op kIntUnaryOps[] = {Op::Negate, Op::Complement, Op::Abs};
constexpr Op kUintAssignOps[] = {Op::Add, Op::Subtract, Op::Multiply,  Op::And,
                                 Op::Or,  Op::Xor,      Op::ShiftLeft, Op::ShiftRight};
constexpr Op kIntAssignOps[] = {Op::And, Op::Or, Op::Xor};

// Function arguments can be worked out in any order, so never use random_ in two of them.
class Generator {
public:
    explicit Generator(uint64_t seed) : random_(seed) {}

    Program run() {
        program_.types = plainTypes();
        const uint32_t aggregates = 2 + random_.below(4);
        for (uint32_t i = 0; i < aggregates; ++i) makeAggregate();
        countWords(&program_);
        const uint32_t functions = random_.below(5);
        for (uint32_t i = 0; i < functions; ++i) makeFunction();
        makeMain();
        return std::move(program_);
    }

private:
    template <size_t N>
    Op pick(const Op (&ops)[N]) {
        return ops[random_.below(N)];
    }

    uint32_t randomPlain() {
        const uint32_t count = random_.chance(65) ? 1 : 2 + random_.below(3);
        const uint32_t scalar = random_.below(10);
        if (scalar < 1) return plainType(Scalar::Bool, count);
        return plainType(scalar < 5 ? Scalar::Int : Scalar::Uint, count);
    }

    uint32_t randomType() {
        const auto extra = static_cast<uint32_t>(program_.types.size()) - kPlainTypes;
        if (extra == 0 || random_.chance(65)) return randomPlain();
        return kPlainTypes + random_.below(extra);
    }

    void makeAggregate() {
        Type type;
        if (random_.chance(40)) {
            type.kind = TypeKind::Array;
            type.item = randomType();
            type.count = 2 + random_.below(4);
        } else {
            type.kind = TypeKind::Struct;
            const uint32_t fields = 1 + random_.below(4);
            for (uint32_t i = 0; i < fields; ++i) type.fields.push_back(randomType());
        }
        program_.types.push_back(std::move(type));
        countWords(&program_);
        if (program_.types.back().words > kMaxWords) program_.types.pop_back();
    }

    Expr literal(uint32_t type) {
        Expr expr;
        expr.type = type;
        const Scalar scalar = program_.types[type].scalar;
        if (scalar == Scalar::Bool) {
            expr.value = random_.below(2);
        } else if (random_.chance(50)) {
            expr.value = random_.below(10);
        } else {
            expr.value = kAwkward[random_.below(static_cast<uint32_t>(std::size(kAwkward)))];
        }
        return expr;
    }

    static Expr variable(uint32_t index, uint32_t type) {
        Expr expr;
        expr.kind = ExprKind::Variable;
        expr.type = type;
        expr.value = index;
        return expr;
    }

    // the whole thing, and every part of it with the type we want
    void findPlaces(Expr base, uint32_t wanted, std::vector<Expr>* out) {
        if (base.type == wanted) out->push_back(base);
        const Type& type = program_.types[base.type];
        if (type.kind == TypeKind::Scalar) return;
        Expr part;
        part.args.push_back(std::move(base));
        if (type.kind == TypeKind::Struct) {
            part.kind = ExprKind::Field;
            for (uint32_t i = 0; i < type.fields.size(); ++i) {
                part.value = i;
                part.type = type.fields[i];
                findPlaces(part, wanted, out);
            }
            return;
        }
        part.kind = ExprKind::Index;
        part.type = type.kind == TypeKind::Array ? type.item : plainType(type.scalar);
        part.args.emplace_back();  // filled in once one is picked
        findPlaces(part, wanted, out);
    }

    void fillIndices(Expr* place, uint32_t depth) {
        if (place->kind == ExprKind::Variable) return;
        if (place->kind == ExprKind::Index) {
            const uint32_t count = typeOf(program_, place->args[0]).count;
            place->args[1] = indexExpr(count, depth);
        }
        fillIndices(place->args.data(), depth);
    }

    Expr indexExpr(uint32_t count, uint32_t depth) {
        std::vector<uint32_t> counters;
        for (const uint32_t index : scope_) {
            const uint32_t limit = function_.variables[index].limit;
            if (limit != 0 && limit <= count) counters.push_back(index);
        }
        if (!counters.empty() && random_.chance(60)) {
            const uint32_t index = counters[random_.below(static_cast<uint32_t>(counters.size()))];
            return variable(index, function_.variables[index].type);
        }
        if (depth == 0 || random_.chance(40)) {
            Expr expr = literal(plainType(Scalar::Uint));
            expr.value = random_.below(count);
            return expr;
        }
        const Scalar scalar = random_.chance(30) ? Scalar::Int : Scalar::Uint;
        return expression(plainType(scalar), depth - 1);
    }

    bool place(uint32_t type, bool writable, uint32_t depth, Expr* out) {
        std::vector<Expr> places;
        for (const uint32_t index : scope_) {
            const Variable& item = function_.variables[index];
            if (writable && item.readOnly) continue;
            findPlaces(variable(index, item.type), type, &places);
        }
        if (places.empty()) return false;
        *out = places[random_.below(static_cast<uint32_t>(places.size()))];
        fillIndices(out, depth);
        return true;
    }

    Expr input() {
        Expr expr;
        expr.kind = ExprKind::Input;
        expr.type = plainType(Scalar::Uint);
        expr.value = random_.below(kInputs);
        return expr;
    }

    Expr convert(Expr from, uint32_t type) {
        if (from.type == type) return from;
        Expr expr;
        expr.kind = ExprKind::Convert;
        expr.type = type;
        expr.args.push_back(std::move(from));
        return expr;
    }

    Expr leaf(uint32_t type) {
        Expr expr;
        if (random_.chance(75) && place(type, false, 0, &expr)) return expr;
        const Type info = program_.types[type];
        if (info.count > 1) {
            expr = {};
            expr.kind = ExprKind::Construct;
            expr.type = type;
            const uint32_t args = random_.chance(30) ? 1 : info.count;
            for (uint32_t i = 0; i < args; ++i) expr.args.push_back(leaf(plainType(info.scalar)));
            return expr;
        }
        // a condition that never changes hides everything under it
        if (info.scalar == Scalar::Bool && random_.chance(85)) {
            const uint32_t from = plainType(random_.chance(50) ? Scalar::Int : Scalar::Uint);
            const Op op = pick(kCompareOps);
            return node(ExprKind::Binary, op, type, {leaf(from), leaf(from)});
        }
        if (isMain_ && random_.chance(60)) return convert(input(), type);
        return literal(type);
    }

    Expr node(ExprKind kind, Op op, uint32_t type, std::vector<Expr> args) {
        Expr expr;
        expr.kind = kind;
        expr.op = op;
        expr.type = type;
        expr.args = std::move(args);
        return expr;
    }

    Expr binary(Op op, uint32_t type, uint32_t from, uint32_t depth) {
        std::vector<Expr> args;
        args.push_back(expression(from, depth - 1));
        args.push_back(expression(from, depth - 1));
        return node(ExprKind::Binary, op, type, std::move(args));
    }

    // looks like it does something, but gives back what it was given
    Expr unchanged(uint32_t type, uint32_t depth) {
        const Type info = program_.types[type];
        Expr inner = expression(type, depth - 1);
        Expr same = expression(plainType(info.scalar), 0);
        if (info.count > 1) {
            same = node(ExprKind::Construct, Op::None, type, {std::move(same)});
        }
        if (random_.chance(50)) {
            Expr once = node(ExprKind::Binary, Op::Xor, type, {std::move(inner), same});
            return node(ExprKind::Binary, Op::Xor, type, {std::move(once), std::move(same)});
        }
        Expr more = node(ExprKind::Binary, Op::Add, type, {std::move(inner), same});
        return node(ExprKind::Binary, Op::Subtract, type, {std::move(more), std::move(same)});
    }

    bool call(uint32_t type, bool changesFirst, uint32_t depth, Expr* out) {
        std::vector<uint32_t> found;
        for (size_t i = 0; i < program_.functions.size(); ++i) {
            const Function& function = program_.functions[i];
            if (function.changesFirst != changesFirst) continue;
            if (changesFirst || function.returns == type) found.push_back(static_cast<uint32_t>(i));
        }
        if (found.empty()) return false;
        const uint32_t index = found[random_.below(static_cast<uint32_t>(found.size()))];
        const Function function = program_.functions[index];
        Expr expr;
        expr.kind = ExprKind::Call;
        expr.type = function.returns;
        expr.value = index;
        for (uint32_t i = 0; i < function.parameters; ++i) {
            const uint32_t wanted = function.variables[i].type;
            Expr& arg = expr.args.emplace_back();
            if (i == 0 && changesFirst) {
                if (!place(wanted, true, 1, &arg)) return false;
            } else if (isPlain(wanted)) {
                arg = expression(wanted, depth > 0 ? depth - 1 : 0);
            } else if (!place(wanted, false, 1, &arg)) {
                return false;
            }
        }
        *out = std::move(expr);
        return true;
    }

    Expr condition(uint32_t depth) { return expression(plainType(Scalar::Bool), depth); }

    Expr boolean(uint32_t type, uint32_t depth) {
        const uint32_t count = program_.types[type].count;
        const uint32_t choice = random_.below(10);
        if (count == 1 && choice < 3) {
            return binary(random_.chance(50) ? Op::BothTrue : Op::EitherTrue, type, type, depth);
        }
        if (count == 1 && choice == 3) {
            const uint32_t from = plainType(Scalar::Bool, 2 + random_.below(3));
            const Op op = random_.chance(50) ? Op::Any : Op::All;
            return node(ExprKind::Unary, op, type, {expression(from, depth - 1)});
        }
        if (choice == 4) return node(ExprKind::Unary, Op::Not, type, {expression(type, depth - 1)});
        const Scalar from = random_.chance(50) ? Scalar::Int : Scalar::Uint;
        return binary(pick(kCompareOps), type, plainType(from, count), depth);
    }

    Expr swizzle(uint32_t type, uint32_t depth) {
        const Type info = program_.types[type];
        const uint32_t from = 2 + random_.below(3);
        Expr expr = node(ExprKind::Swizzle, Op::None, type,
                         {expression(plainType(info.scalar, from), depth - 1)});
        for (uint32_t i = 0; i < info.count; ++i) expr.value |= random_.below(from) << (i * 2);
        return expr;
    }

    Expr select(uint32_t type, uint32_t depth) {
        const uint32_t count = program_.types[type].count;
        const bool each = count > 1 && random_.chance(50);
        return node(ExprKind::Select, Op::None, type,
                    {expression(plainType(Scalar::Bool, each ? count : 1), depth - 1),
                     expression(type, depth - 1), expression(type, depth - 1)});
    }

    // only for plain types
    Expr expression(uint32_t type, uint32_t depth) {
        if (depth == 0 || random_.chance(15)) return leaf(type);
        const Type info = program_.types[type];
        const uint32_t choice = random_.below(100);
        Expr called;
        if (choice < 10 && call(type, false, depth, &called)) return called;
        if (choice < 20) return select(type, depth);
        if (choice < 28) return swizzle(type, depth);
        if (info.scalar == Scalar::Bool) return boolean(type, depth);
        const bool isInt = info.scalar == Scalar::Int;
        if (choice < 40) {
            const Scalar others[] = {isInt ? Scalar::Uint : Scalar::Int, Scalar::Bool};
            const Scalar from = others[random_.chance(80) ? 0 : 1];
            return convert(expression(plainType(from, info.count), depth - 1), type);
        }
        if (choice < 45) return unchanged(type, depth);
        if (choice < 57) {
            const Op op = isInt ? pick(kIntUnaryOps) : pick(kUintUnaryOps);
            return node(ExprKind::Unary, op, type, {expression(type, depth - 1)});
        }
        return binary(isInt ? pick(kIntOps) : pick(kUintOps), type, type, depth);
    }

    // a value to start a new variable with, of any type
    Expr initial(uint32_t type, uint32_t depth) {
        if (isPlain(type)) return expression(type, depth);
        Expr expr;
        if (random_.chance(20) && call(type, false, 1, &expr)) return expr;
        if (random_.chance(30) && place(type, false, 1, &expr)) return expr;
        expr = {};
        expr.kind = ExprKind::Construct;
        expr.type = type;
        if (random_.chance(20)) return expr;
        const Type info = program_.types[type];
        for (uint32_t i = 0; info.kind == TypeKind::Array && i < info.count; ++i) {
            expr.args.push_back(initial(info.item, 1));
        }
        for (const uint32_t field : info.fields) expr.args.push_back(initial(field, 1));
        return expr;
    }

    uint32_t addVariable(uint32_t type, bool readOnly = false, uint32_t limit = 0) {
        Variable item;
        item.type = type;
        item.readOnly = readOnly;
        item.limit = limit;
        function_.variables.push_back(item);
        return static_cast<uint32_t>(function_.variables.size() - 1);
    }

    Stmt declareStatement() {
        Stmt stmt;
        stmt.kind = StmtKind::Declare;
        Expr called;
        if (random_.chance(25) && call(0, true, 2, &called)) {
            stmt.exprs.push_back(std::move(called));
        } else {
            stmt.exprs.push_back(initial(randomType(), 3));
        }
        stmt.variable = addVariable(stmt.exprs[0].type);
        scope_.push_back(stmt.variable);
        return stmt;
    }

    bool assignStatement(Stmt* out) {
        Stmt stmt;
        stmt.kind = StmtKind::Assign;
        const uint32_t type = randomType();
        Expr target;
        if (!place(type, true, 2, &target)) return false;
        if (!isPlain(type)) {
            Expr value;
            if (!place(type, false, 2, &value)) return false;
            if (value.kind == ExprKind::Variable && target.kind == ExprKind::Variable &&
                value.value == target.value) {
                return false;
            }
            stmt.exprs = {std::move(target), std::move(value)};
            *out = std::move(stmt);
            return true;
        }
        const Type info = program_.types[type];
        if (info.count > 1 && random_.chance(40)) target = swizzleTarget(std::move(target));
        if (info.scalar != Scalar::Bool && random_.chance(40)) {
            stmt.op = info.scalar == Scalar::Int ? pick(kIntAssignOps) : pick(kUintAssignOps);
        }
        Expr value = expression(target.type, 3);
        stmt.exprs = {std::move(target), std::move(value)};
        *out = std::move(stmt);
        return true;
    }

    // can't write to the same component twice
    Expr swizzleTarget(Expr target) {
        const Type info = typeOf(program_, target);
        uint32_t order[] = {0, 1, 2, 3};
        for (uint32_t i = info.count - 1; i > 0; --i)
            std::swap(order[i], order[random_.below(i + 1)]);
        const uint32_t count = 1 + random_.below(info.count);
        Expr expr =
            node(ExprKind::Swizzle, Op::None, plainType(info.scalar, count), {std::move(target)});
        for (uint32_t i = 0; i < count; ++i) expr.value |= order[i] << (i * 2);
        return expr;
    }

    Stmt loopStatement(uint32_t depth) {
        Stmt stmt;
        const StmtKind kinds[] = {StmtKind::For, StmtKind::For, StmtKind::While, StmtKind::DoWhile};
        stmt.kind = kinds[random_.below(4)];
        stmt.count = 1 + random_.below(5);
        const Scalar scalar = random_.chance(50) ? Scalar::Int : Scalar::Uint;
        stmt.variable =
            addVariable(plainType(scalar), true, stmt.kind == StmtKind::For ? stmt.count : 0);
        if (random_.chance(30)) stmt.exprs.push_back(condition(2));
        scope_.push_back(stmt.variable);
        const bool canBreak = std::exchange(canBreak_, true);
        const bool canContinue = std::exchange(canContinue_, true);
        stmt.body = block(1 + random_.below(3), depth - 1);
        canBreak_ = canBreak;
        canContinue_ = canContinue;
        scope_.pop_back();
        return stmt;
    }

    Stmt switchStatement(uint32_t depth) {
        Stmt stmt;
        stmt.kind = StmtKind::Switch;
        const uint32_t cases = 2 + random_.below(3);
        Expr mask = literal(plainType(Scalar::Uint));
        mask.value = 7;
        stmt.exprs.push_back(node(ExprKind::Binary, Op::And, plainType(Scalar::Uint),
                                  {expression(plainType(Scalar::Uint), 2), std::move(mask)}));
        const bool canBreak = std::exchange(canBreak_, true);
        uint32_t label = random_.below(2);
        for (uint32_t i = 0; i < cases; ++i) {
            Stmt item;
            item.kind = StmtKind::Case;
            const uint32_t labels = i + 1 == cases ? 0 : 1 + random_.below(2);
            for (uint32_t k = 0; k < labels; ++k) item.labels.push_back(label++);
            item.body = block(1 + random_.below(2), depth - 1);
            item.fallsThrough = i + 1 != cases && random_.chance(20);
            stmt.body.push_back(std::move(item));
        }
        canBreak_ = canBreak;
        return stmt;
    }

    Stmt ifStatement(uint32_t depth) {
        Stmt stmt;
        stmt.kind = StmtKind::If;
        stmt.exprs.push_back(condition(3));
        stmt.body = block(1 + random_.below(3), depth - 1);
        if (random_.chance(25)) addJump(&stmt.body);
        if (random_.chance(40)) stmt.other = block(1 + random_.below(2), depth - 1);
        return stmt;
    }

    void addJump(Block* body) {
        Stmt stmt;
        const uint32_t choice = random_.below(3);
        if (choice == 0 && canBreak_) {
            stmt.kind = StmtKind::Break;
        } else if (choice == 1 && canContinue_) {
            stmt.kind = StmtKind::Continue;
        } else if (!isMain_ && isPlain(function_.returns)) {
            stmt.kind = StmtKind::Return;
            stmt.exprs.push_back(expression(function_.returns, 2));
        } else {
            return;
        }
        body->push_back(std::move(stmt));
    }

    Stmt output(uint32_t slot, Expr value) {
        Stmt stmt;
        stmt.kind = StmtKind::Output;
        stmt.count = slot;
        stmt.op = random_.chance(95) ? Op::Add : Op::None;
        stmt.exprs.push_back(std::move(value));
        return stmt;
    }

    Stmt statement(uint32_t depth) {
        const uint32_t choice = random_.below(100);
        if (depth > 0 && choice < 18) return ifStatement(depth);
        if (depth > 0 && choice < 34) return loopStatement(depth);
        if (depth > 0 && choice < 42) return switchStatement(depth);
        if (isMain_ && choice < 48) {
            const uint32_t slot = random_.below(kOutputs);
            return output(slot, expression(plainType(Scalar::Uint), 3));
        }
        Stmt stmt;
        if (choice < 80 && assignStatement(&stmt)) return stmt;
        return declareStatement();
    }

    void addStatement(uint32_t depth, Block* body) {
        body->push_back(statement(depth));
        const Stmt& made = body->back();
        const bool plain = made.kind == StmtKind::Assign && isPlain(made.exprs[0].type);
        // before something else writes over it
        if (!isMain_ || !plain || random_.chance(50)) return;
        const Type& type = typeOf(program_, made.exprs[0]);
        Expr value = made.exprs[0];
        if (type.count > 1) {
            const uint32_t component = random_.below(type.count);
            value = node(ExprKind::Swizzle, Op::None, plainType(type.scalar), {std::move(value)});
            value.value = component;
        }
        body->push_back(output(random_.below(kOutputs), std::move(value)));
    }

    Block block(uint32_t count, uint32_t depth) {
        const size_t outside = scope_.size();
        Block body;
        for (uint32_t i = 0; i < count; ++i) addStatement(depth, &body);
        const std::vector<uint32_t> made(scope_.begin() + static_cast<ptrdiff_t>(outside),
                                         scope_.end());
        for (const uint32_t index : made) {
            useVariable(index, &body);
        }
        scope_.resize(outside);
        return body;
    }

    // otherwise compilers would throw most of the shader away
    void useVariable(uint32_t index, Block* body) {
        std::vector<Expr> leaves;
        addLeaves(variable(index, function_.variables[index].type), &leaves);
        if (leaves.empty()) return;
        Expr value = std::move(leaves[random_.below(static_cast<uint32_t>(leaves.size()))]);
        fillIndices(&value, 1);
        if (isMain_) {
            body->push_back(output(random_.below(kOutputs), std::move(value)));
            return;
        }
        Stmt stmt;
        stmt.kind = StmtKind::Assign;
        stmt.op = Op::Xor;
        Expr target;
        if (!place(plainType(Scalar::Uint), true, 1, &target)) return;
        stmt.exprs = {std::move(target), convert(std::move(value), plainType(Scalar::Uint))};
        body->push_back(std::move(stmt));
    }

    void makeFunction() {
        function_ = {};
        scope_.clear();
        isMain_ = false;
        canBreak_ = canContinue_ = false;
        function_.parameters = 1 + random_.below(3);
        for (uint32_t i = 0; i < function_.parameters; ++i)
            scope_.push_back(addVariable(randomType()));
        const bool isStruct = program_.types[function_.variables[0].type].kind == TypeKind::Struct;
        function_.changesFirst = random_.chance(40);
        function_.method = isStruct && random_.chance(50);
        // only a [mutating] method can change what it was called on
        function_.variables[0].readOnly = function_.method && !function_.changesFirst;
        do {
            function_.returns = randomType();
        } while (program_.types[function_.returns].kind == TypeKind::Array);
        Block body;
        const uint32_t count = 1 + random_.below(4);
        for (uint32_t i = 0; i < count; ++i) body.push_back(statement(2));
        Stmt last;
        if (!isPlain(function_.returns)) {
            last.kind = StmtKind::Declare;
            last.exprs.push_back(initial(function_.returns, 1));
            last.variable = addVariable(function_.returns);
            const Expr made = variable(last.variable, function_.returns);
            body.push_back(std::move(last));
            last = {};
            last.exprs.push_back(made);
        } else {
            last.exprs.push_back(expression(function_.returns, 3));
        }
        last.kind = StmtKind::Return;
        body.push_back(std::move(last));
        function_.body = std::move(body);
        program_.functions.push_back(std::move(function_));
    }

    void addLeaves(const Expr& base, std::vector<Expr>* out) {
        for (const Scalar scalar : {Scalar::Bool, Scalar::Int, Scalar::Uint}) {
            findPlaces(base, plainType(scalar), out);
        }
    }

    bool holdsBool(uint32_t type) const {
        const Type& info = program_.types[type];
        if (info.kind == TypeKind::Array) return holdsBool(info.item);
        if (info.kind != TypeKind::Struct) return info.scalar == Scalar::Bool;
        return std::any_of(info.fields.begin(), info.fields.end(),
                           [this](uint32_t field) { return holdsBool(field); });
    }

    void makeMain() {
        function_ = {};
        scope_.clear();
        isMain_ = true;
        canBreak_ = canContinue_ = false;
        for (const Storage storage : {Storage::Static, Storage::Scratch}) {
            const auto extra = static_cast<uint32_t>(program_.types.size()) - kPlainTypes;
            if (extra == 0 || !random_.chance(50)) continue;
            const uint32_t type = kPlainTypes + random_.below(extra);
            if (program_.types[type].kind != TypeKind::Struct) continue;
            // Slang makes invalid WGSL for these, which would hide anything else that's wrong
            if (storage == Storage::Scratch && holdsBool(type) && random_.chance(90)) continue;
            const uint32_t index = addVariable(type);
            function_.variables[index].storage = storage;
            scope_.push_back(index);
        }
        Block body;
        const uint32_t count = 6 + random_.below(10);
        for (uint32_t i = 0; i < count; ++i) addStatement(3, &body);
        std::vector<Expr> leaves;
        for (const uint32_t index : scope_) {
            addLeaves(variable(index, function_.variables[index].type), &leaves);
        }
        for (uint32_t i = 0; i < 2 * kOutputs && !leaves.empty(); ++i) {
            const uint32_t which = random_.below(static_cast<uint32_t>(leaves.size()));
            Expr value = std::move(leaves[which]);
            leaves.erase(leaves.begin() + which);
            fillIndices(&value, 1);
            body.push_back(output(i % kOutputs, std::move(value)));
            body.back().op = Op::Add;
        }
        function_.body = std::move(body);
        program_.functions.push_back(std::move(function_));
    }

    Random random_;
    Program program_;
    Function function_;
    std::vector<uint32_t> scope_;
    bool isMain_ = false;
    bool canBreak_ = false;
    bool canContinue_ = false;
};

}

uint32_t Random::bits() {
    // splitmix64
    state_ += 0x9e3779b97f4a7c15u;
    uint64_t mixed = state_;
    mixed = (mixed ^ (mixed >> 30)) * 0xbf58476d1ce4e5b9u;
    mixed = (mixed ^ (mixed >> 27)) * 0x94d049bb133111ebu;
    return static_cast<uint32_t>((mixed ^ (mixed >> 31)) >> 32);
}

Shader generate(uint64_t seed) {
    Random random(seed);
    Shader shader;
    // some programs run for too long, so try another
    do {
        const uint64_t high = random.bits();
        shader.program = Generator((high << 32) | random.bits()).run();
        shader.input.resize(size_t{kThreads} * kInputs);
        for (uint32_t& word : shader.input) {
            const uint32_t awkward = random.below(static_cast<uint32_t>(std::size(kAwkward)));
            word = random.chance(60) ? kAwkward[awkward] : random.bits();
        }
    } while (!isValid(shader.program) || !evaluate(shader.program, shader.input, &shader.expected));
    return shader;
}

}
