#include <cstddef>

#include "program.h"

namespace hunt {

namespace {

const char* symbol(Op op) {
    switch (op) {
        case Op::Add:
        case Op::SmallAdd:
            return "+";
        case Op::Subtract:
        case Op::SmallSubtract:
            return "-";
        case Op::Multiply:
        case Op::SmallMultiply:
            return "*";
        case Op::Divide:
            return "/";
        case Op::Remainder:
            return "%";
        case Op::And:
            return "&";
        case Op::Or:
            return "|";
        case Op::Xor:
            return "^";
        case Op::ShiftLeft:
            return "<<";
        case Op::ShiftRight:
            return ">>";
        case Op::Less:
            return "<";
        case Op::LessEqual:
            return "<=";
        case Op::Greater:
            return ">";
        case Op::GreaterEqual:
            return ">=";
        case Op::Equal:
            return "==";
        case Op::NotEqual:
            return "!=";
        case Op::BothTrue:
            return "&&";
        case Op::EitherTrue:
            return "||";
        case Op::Complement:
            return "~";
        case Op::Not:
            return "!";
        case Op::Negate:
            return "-";
        case Op::Abs:
            return "abs";
        case Op::CountBits:
            return "countbits";
        case Op::ReverseBits:
            return "reversebits";
        case Op::FirstBitLow:
            return "firstbitlow";
        case Op::FirstBitHigh:
            return "firstbithigh";
        case Op::Any:
            return "any";
        case Op::All:
            return "all";
        case Op::Min:
            return "min";
        case Op::Max:
            return "max";
        case Op::None:
            break;
    }
    return "";
}

std::string number(uint32_t value) { return std::to_string(value); }

class Printer {
public:
    explicit Printer(const Program& program) : program_(program) { findUsed(); }

    std::string print() {
        for (size_t i = 0; i < program_.types.size(); ++i) {
            if (usedTypes_[i] && program_.types[i].kind == TypeKind::Struct) {
                printStruct(static_cast<uint32_t>(i));
            }
        }
        const Function& main = program_.functions.back();
        line("struct Block");
        open();
        line("StructuredBuffer<uint> input;");
        line("RWStructuredBuffer<uint> output;");
        for (size_t i = 0; i < main.variables.size(); ++i) {
            const Variable& variable = main.variables[i];
            if (variable.storage == Storage::Scratch && usedVariables_[i]) {
                line("RWStructuredBuffer<" + typeName(variable.type) + "> scratch;");
            }
        }
        close(";");
        line("");
        line("ParameterBlock<Block> block;");
        line("");
        for (size_t i = 0; i < main.variables.size(); ++i) {
            const Variable& variable = main.variables[i];
            if (variable.storage != Storage::Static || !usedVariables_[i]) continue;
            line("static " + declare(variable.type, "g" + number(static_cast<uint32_t>(i))) +
                 " = {};");
            line("");
        }
        for (size_t i = 0; i + 1 < program_.functions.size(); ++i) {
            if (usedFunctions_[i] && !program_.functions[i].method) printFunction(i);
        }
        line("[shader(\"compute\")]");
        line("[numthreads(" + number(kGroupThreads) + ", 1, 1)]");
        line("void hunt(uint3 id : SV_DispatchThreadID)");
        function_ = &main;
        open();
        block(main.body);
        close("");
        return std::move(out_);
    }

private:
    void line(const std::string& text) {
        if (!text.empty()) out_.append(size_t{indent_} * 4, ' ');
        out_ += text + "\n";
    }

    void open() {
        line("{");
        ++indent_;
    }

    void close(const char* after) {
        --indent_;
        line(std::string("}") + after);
    }

    void useType(uint32_t type) {
        if (usedTypes_[type]) return;
        usedTypes_[type] = true;
        const Type& info = program_.types[type];
        if (info.kind == TypeKind::Array) useType(info.item);
        for (const uint32_t field : info.fields) useType(field);
    }

    void useExpr(const Expr& expr, bool isMain) {
        useType(expr.type);
        if (expr.kind == ExprKind::Variable && isMain) usedVariables_[expr.value] = true;
        if (expr.kind == ExprKind::Call) useFunction(expr.value);
        for (const Expr& arg : expr.args) useExpr(arg, isMain);
    }

    void useBlock(const Block& statements, bool isMain) {
        for (const Stmt& stmt : statements) {
            for (const Expr& expr : stmt.exprs) useExpr(expr, isMain);
            useBlock(stmt.body, isMain);
            useBlock(stmt.other, isMain);
        }
    }

    void useFunction(size_t index) {
        if (usedFunctions_[index]) return;
        usedFunctions_[index] = true;
        const Function& function = program_.functions[index];
        for (uint32_t i = 0; i < function.parameters; ++i) useType(function.variables[i].type);
        useBlock(function.body, index + 1 == program_.functions.size());
    }

    void findUsed() {
        usedTypes_.resize(program_.types.size());
        usedFunctions_.resize(program_.functions.size());
        usedVariables_.resize(program_.functions.back().variables.size());
        useFunction(program_.functions.size() - 1);
    }

    std::string typeName(uint32_t type) const {
        const Type& info = program_.types[type];
        if (info.kind == TypeKind::Struct) return "S" + number(type - kPlainTypes);
        if (info.kind == TypeKind::Array) return typeName(info.item);
        const char* const names[] = {"bool", "int", "uint"};
        const std::string name = names[static_cast<size_t>(info.scalar)];
        return info.count == 1 ? name : name + number(info.count);
    }

    std::string declare(uint32_t type, const std::string& name) const {
        std::string sizes;
        for (uint32_t at = type; program_.types[at].kind == TypeKind::Array;
             at = program_.types[at].item) {
            sizes += "[" + number(program_.types[at].count) + "]";
        }
        return typeName(type) + " " + name + sizes;
    }

    std::string variableName(uint32_t variable) const {
        const Storage storage = function_->variables[variable].storage;
        if (storage == Storage::Scratch) return "block.scratch[id.x]";
        if (storage == Storage::Static) return "g" + number(variable);
        return function_->method && variable == 0 ? "this" : "v" + number(variable);
    }

    std::string literal(const Expr& expr) const {
        const Scalar scalar = typeOf(program_, expr).scalar;
        if (scalar == Scalar::Bool) return expr.value != 0 ? "true" : "false";
        if (scalar == Scalar::Uint) return number(expr.value) + "u";
        if ((expr.value >> 31) == 0) return number(expr.value);
        if (expr.value == 0x80000000u) return "int(0x80000000u)";
        return "(-" + number(0 - expr.value) + ")";
    }

    std::string unary(const Expr& expr) const {
        const std::string value = print(expr.args[0]);
        const std::string name = symbol(expr.op);
        const bool isInt = typeOf(program_, expr.args[0]).scalar == Scalar::Int;
        // the smallest int has no positive version
        const bool halve = isInt && (expr.op == Op::Negate || expr.op == Op::Abs);
        const std::string safe = halve ? "(" + value + " >> 1)" : value;
        if (name.size() == 1) return "(" + name + safe + ")";
        return name + "(" + safe + ")";
    }

    std::string binary(const Expr& expr) const {
        std::string a = print(expr.args[0]);
        std::string b = print(expr.args[1]);
        const std::string middle = std::string(" ") + symbol(expr.op) + " ";
        const Type& type = typeOf(program_, expr.args[0]);
        const bool isInt = type.scalar == Scalar::Int;
        switch (expr.op) {
            case Op::Min:
            case Op::Max:
                return std::string(symbol(expr.op)) + "(" + a + ", " + b + ")";
            case Op::SmallAdd:
            case Op::SmallSubtract:
                return "((" + a + " >> 2)" + middle + "(" + b + " >> 2))";
            case Op::SmallMultiply:
                return "((" + a + " >> 17)" + middle + "(" + b + " >> 17))";
            case Op::Divide:
            case Op::Remainder:
                if (!safeDivisor(expr.args[1])) {
                    b = isInt ? "((" + b + " & -2) | 2)" : "(" + b + " | 1u)";
                }
                break;
            case Op::ShiftLeft:
            case Op::ShiftRight:
                b = shiftAmount(expr.args[1], b);
                break;
            default:
                break;
        }
        const bool wraps = expr.op == Op::Add || expr.op == Op::Subtract ||
                           expr.op == Op::Multiply || expr.op == Op::ShiftLeft;
        if (isInt && wraps) {
            const std::string plain = typeName(plainType(Scalar::Uint, type.count));
            if (expr.op != Op::ShiftLeft) b = plain + "(" + b + ")";
            return typeName(expr.type) + "(" + plain + "(" + a + ")" + middle + b + ")";
        }
        return "(" + a + middle + b + ")";
    }

    static std::string shiftAmount(const Expr& expr, const std::string& text) {
        return expr.kind == ExprKind::Literal && expr.value < 32 ? text : "(" + text + " & 31)";
    }

    std::string list(const std::vector<Expr>& args, size_t first = 0) const {
        std::string out;
        for (size_t i = first; i < args.size(); ++i) {
            out += (i == first ? "" : ", ") + print(args[i]);
        }
        return out;
    }

    std::string index(const Expr& expr) const {
        const Type& type = typeOf(program_, expr.args[0]);
        const Expr& at = expr.args[1];
        std::string text = print(at);
        if (!safeIndex(*function_, at, type.count)) {
            if (typeOf(program_, at).scalar == Scalar::Int) text = "uint(" + text + ")";
            const bool powerOf2 = (type.count & (type.count - 1)) == 0;
            text += powerOf2 ? " & " + number(type.count - 1) : " % " + number(type.count);
        }
        return print(expr.args[0]) + "[" + text + "]";
    }

    std::string print(const Expr& expr) const {
        switch (expr.kind) {
            case ExprKind::Literal:
                return literal(expr);
            case ExprKind::Variable:
                return variableName(expr.value);
            case ExprKind::Input:
                return "block.input[id.x * " + number(kInputs) + " + " + number(expr.value) + "]";
            case ExprKind::Field:
                return print(expr.args[0]) + ".m" + number(expr.value);
            case ExprKind::Index:
                return index(expr);
            case ExprKind::Swizzle: {
                std::string out = print(expr.args[0]) + ".";
                for (uint32_t i = 0; i < typeOf(program_, expr).count; ++i) {
                    out += "xyzw"[(expr.value >> (i * 2)) & 3];
                }
                return out;
            }
            case ExprKind::Unary:
                return unary(expr);
            case ExprKind::Binary:
                return binary(expr);
            case ExprKind::Select:
                if (typeOf(program_, expr.args[0]).count > 1) {
                    return "select(" + list(expr.args) + ")";
                }
                return "(" + print(expr.args[0]) + " ? " + print(expr.args[1]) + " : " +
                       print(expr.args[2]) + ")";
            case ExprKind::Convert:
                return typeName(expr.type) + "(" + print(expr.args[0]) + ")";
            case ExprKind::Construct:
                if (!isPlain(expr.type)) return "{" + list(expr.args) + "}";
                return typeName(expr.type) + "(" + list(expr.args) + ")";
            case ExprKind::Call:
                return call(expr);
        }
        return "";
    }

    std::string call(const Expr& expr) const {
        const std::string name = "f" + number(expr.value);
        if (!program_.functions[expr.value].method) return name + "(" + list(expr.args) + ")";
        return print(expr.args[0]) + "." + name + "(" + list(expr.args, 1) + ")";
    }

    void printStruct(uint32_t type) {
        line("struct " + typeName(type));
        open();
        const std::vector<uint32_t>& fields = program_.types[type].fields;
        for (size_t i = 0; i < fields.size(); ++i) {
            line(declare(fields[i], "m" + number(static_cast<uint32_t>(i))) + ";");
        }
        for (size_t i = 0; i + 1 < program_.functions.size(); ++i) {
            const Function& function = program_.functions[i];
            if (!usedFunctions_[i] || !function.method || function.variables[0].type != type) {
                continue;
            }
            line("");
            if (function.changesFirst) line("[mutating]");
            printFunction(i);
        }
        close(";");
        line("");
    }

    void printFunction(size_t index) {
        const Function& function = program_.functions[index];
        function_ = &function;
        std::string text =
            typeName(function.returns) + " f" + number(static_cast<uint32_t>(index)) + "(";
        const uint32_t first = function.method ? 1 : 0;
        for (uint32_t i = first; i < function.parameters; ++i) {
            if (i > first) text += ", ";
            if (i == 0 && function.changesFirst) text += "inout ";
            text += declare(function.variables[i].type, variableName(i));
        }
        line(text + ")");
        open();
        block(function.body);
        close("");
        if (!function.method) line("");
    }

    void nested(const Block& statements, const char* after = "") {
        open();
        block(statements);
        close(after);
    }

    // the condition that keeps a loop going
    std::string going(const Stmt& stmt) const {
        const std::string name = variableName(stmt.variable);
        const std::string limit = name + " < " + number(stmt.count);
        return stmt.exprs.empty() ? limit : limit + " && " + print(stmt.exprs[0]);
    }

    void loop(const Stmt& stmt) {
        const std::string name = variableName(stmt.variable);
        const std::string start = declare(function_->variables[stmt.variable].type, name) + " = 0;";
        if (stmt.kind == StmtKind::For) {
            line("for (" + start + " " + going(stmt) + "; ++" + name + ")");
            nested(stmt.body);
            return;
        }
        line(start);
        line(stmt.kind == StmtKind::While ? "while (" + going(stmt) + ")" : "do");
        open();
        line("++" + name + ";");
        block(stmt.body);
        close(stmt.kind == StmtKind::While ? "" : (" while (" + going(stmt) + ");").c_str());
    }

    void printCase(const Stmt& stmt) {
        for (const uint32_t label : stmt.labels) line("case " + number(label) + ":");
        if (stmt.labels.empty()) line("default:");
        ++indent_;
        block(stmt.body);
        const bool jumps = !stmt.body.empty() && (stmt.body.back().kind == StmtKind::Break ||
                                                  stmt.body.back().kind == StmtKind::Return ||
                                                  stmt.body.back().kind == StmtKind::Continue);
        if (!stmt.fallsThrough && !jumps) line("break;");
        --indent_;
    }

    void block(const Block& statements) {
        for (const Stmt& stmt : statements) statement(stmt);
    }

    void statement(const Stmt& stmt) {
        switch (stmt.kind) {
            case StmtKind::Declare:
                line(declare(stmt.exprs[0].type, variableName(stmt.variable)) + " = " +
                     print(stmt.exprs[0]) + ";");
                break;
            case StmtKind::Assign: {
                std::string value = print(stmt.exprs[1]);
                if (stmt.op == Op::ShiftLeft || stmt.op == Op::ShiftRight) {
                    value = shiftAmount(stmt.exprs[1], value);
                }
                line(print(stmt.exprs[0]) + " " + symbol(stmt.op) + "= " + value + ";");
                break;
            }
            case StmtKind::If:
                line("if (" + print(stmt.exprs[0]) + ")");
                nested(stmt.body);
                if (stmt.other.empty()) break;
                line("else");
                nested(stmt.other);
                break;
            case StmtKind::For:
            case StmtKind::While:
            case StmtKind::DoWhile:
                loop(stmt);
                break;
            case StmtKind::Switch:
                line("switch (" + print(stmt.exprs[0]) + ")");
                line("{");
                block(stmt.body);
                line("}");
                break;
            case StmtKind::Case:
                printCase(stmt);
                break;
            case StmtKind::Break:
                line("break;");
                break;
            case StmtKind::Continue:
                line("continue;");
                break;
            case StmtKind::Return:
                line("return " + print(stmt.exprs[0]) + ";");
                break;
            case StmtKind::Output:
                line("block.output[id.x * " + number(kOutputs) + " + " + number(stmt.count) + "] " +
                     symbol(stmt.op) + "= uint(" + print(stmt.exprs[0]) + ");");
                break;
        }
    }

    const Program& program_;
    const Function* function_ = nullptr;
    std::vector<bool> usedTypes_;
    std::vector<bool> usedFunctions_;
    std::vector<bool> usedVariables_;  // of main
    std::string out_;
    uint32_t indent_ = 0;
};

}

std::string printProgram(const Program& program) { return Printer(program).print(); }

}
