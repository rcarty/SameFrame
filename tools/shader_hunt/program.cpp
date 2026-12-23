#include "program.h"

#include <algorithm>
#include <cstddef>

namespace hunt {

namespace {

constexpr uint32_t kSizes = 3;  // of vector, from 2 to 4

struct Scope {
    const Program& program;
    const Function& function;
    size_t index = 0;
    std::vector<bool> visible;
};

bool checkExpr(const Scope& scope, const Expr& expr) {
    if (expr.kind == ExprKind::Variable && !scope.visible[expr.value]) return false;
    if (expr.kind == ExprKind::Call && expr.value >= scope.index) return false;
    return std::all_of(expr.args.begin(), expr.args.end(),
                       [&](const Expr& arg) { return checkExpr(scope, arg); });
}

bool isJump(const Stmt& stmt) {
    return stmt.kind == StmtKind::Break || stmt.kind == StmtKind::Continue ||
           stmt.kind == StmtKind::Return;
}

bool checkBlock(Scope& scope, const Block& block, bool canBreak, bool canContinue) {
    const std::vector<bool> outside = scope.visible;
    for (size_t i = 0; i < block.size(); ++i) {
        const Stmt& stmt = block[i];
        if (isJump(stmt) && i + 1 != block.size()) return false;
        if (stmt.kind == StmtKind::Break && !canBreak) return false;
        if (stmt.kind == StmtKind::Continue && !canContinue) return false;
        if (stmt.kind == StmtKind::Switch && stmt.body.empty()) return false;
        const bool loops = stmt.kind == StmtKind::For || stmt.kind == StmtKind::While ||
                           stmt.kind == StmtKind::DoWhile;
        if (loops) scope.visible[stmt.variable] = true;
        for (const Expr& expr : stmt.exprs) {
            if (!checkExpr(scope, expr)) return false;
        }
        const bool breaks = canBreak || loops || stmt.kind == StmtKind::Case;
        if (!checkBlock(scope, stmt.body, breaks, canContinue || loops) ||
            !checkBlock(scope, stmt.other, canBreak, canContinue)) {
            return false;
        }
        if (loops) scope.visible[stmt.variable] = false;
        if (stmt.kind == StmtKind::Declare) scope.visible[stmt.variable] = true;
    }
    scope.visible = outside;
    return true;
}

}

uint32_t plainType(Scalar scalar, uint32_t count) {
    const auto base = static_cast<uint32_t>(scalar);
    return count == 1 ? base : kSizes + base * kSizes + count - 2;
}

std::vector<Type> plainTypes() {
    std::vector<Type> types(kPlainTypes);
    for (const Scalar scalar : {Scalar::Bool, Scalar::Int, Scalar::Uint}) {
        for (uint32_t count = 1; count <= 4; ++count) {
            Type& type = types[plainType(scalar, count)];
            type.kind = count == 1 ? TypeKind::Scalar : TypeKind::Vector;
            type.scalar = scalar;
            type.count = count;
            type.words = count;
        }
    }
    return types;
}

const Type& typeOf(const Program& program, const Expr& expr) { return program.types[expr.type]; }

bool isPlain(uint32_t type) { return type < kPlainTypes; }

void countWords(Program* program) {
    for (Type& type : program->types) {
        if (type.kind == TypeKind::Array) type.words = program->types[type.item].words * type.count;
        if (type.kind != TypeKind::Struct) continue;
        type.words = 0;
        for (const uint32_t field : type.fields) type.words += program->types[field].words;
    }
}

bool safeDivisor(const Expr& expr) {
    return expr.kind == ExprKind::Literal && expr.value != 0 && expr.value != UINT32_MAX;
}

bool safeIndex(const Function& function, const Expr& index, uint32_t count) {
    if (index.kind == ExprKind::Literal) return index.value < count;
    if (index.kind != ExprKind::Variable) return false;
    const uint32_t limit = function.variables[index.value].limit;
    return limit != 0 && limit <= count;
}

bool isPlace(const Expr& expr) {
    if (expr.kind == ExprKind::Variable) return true;
    const bool part = expr.kind == ExprKind::Field || expr.kind == ExprKind::Index;
    return part && isPlace(expr.args[0]);
}

bool isValid(const Program& program) {
    for (size_t i = 0; i < program.functions.size(); ++i) {
        const Function& function = program.functions[i];
        Scope scope{program, function, i, std::vector<bool>(function.variables.size())};
        for (size_t k = 0; k < function.variables.size(); ++k) {
            scope.visible[k] =
                k < function.parameters || function.variables[k].storage != Storage::Local;
        }
        if (!checkBlock(scope, function.body, false, false)) return false;
        const bool isMain = i + 1 == program.functions.size();
        const bool returns =
            !function.body.empty() && function.body.back().kind == StmtKind::Return;
        if (returns == isMain) return false;
    }
    return true;
}

}
