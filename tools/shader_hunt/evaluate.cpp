#include <algorithm>
#include <array>
#include <cstddef>

#include "program.h"

namespace hunt {

namespace {

constexpr uint32_t kMaxSteps = 3000;  // for each thread

using Value = std::array<uint32_t, kMaxWords>;

enum class Flow : uint8_t { Next, Break, Continue, Return };

int32_t asSigned(uint32_t value) { return static_cast<int32_t>(value); }

uint32_t asUnsigned(int32_t value) { return static_cast<uint32_t>(value); }

// spelt out, as C++17 leaves >> open for negative numbers
uint32_t shiftSigned(uint32_t value, uint32_t amount) {
    if ((value >> 31) == 0 || amount == 0) return value >> amount;
    return (value >> amount) | (UINT32_MAX << (32 - amount));
}

uint32_t countBits(uint32_t value) {
    uint32_t count = 0;
    for (; value != 0; value &= value - 1) ++count;
    return count;
}

uint32_t reverseBits(uint32_t value) {
    uint32_t out = 0;
    for (uint32_t i = 0; i < 32; ++i) out |= ((value >> i) & 1) << (31 - i);
    return out;
}

uint32_t lowestBit(uint32_t value) {
    for (uint32_t i = 0; i < 32; ++i) {
        if (((value >> i) & 1) != 0) return i;
    }
    return UINT32_MAX;
}

uint32_t highestBit(uint32_t value) {
    for (uint32_t i = 32; i > 0; --i) {
        if (((value >> (i - 1)) & 1) != 0) return i - 1;
    }
    return UINT32_MAX;
}

uint32_t unary(Op op, Scalar scalar, uint32_t a) {
    switch (op) {
        case Op::Negate:
            return scalar == Scalar::Int ? 0 - shiftSigned(a, 1) : 0 - a;
        case Op::Complement:
            return ~a;
        case Op::Not:
            return a == 0 ? 1 : 0;
        case Op::Abs: {
            const uint32_t half = shiftSigned(a, 1);
            return (half >> 31) != 0 ? 0 - half : half;
        }
        case Op::CountBits:
            return countBits(a);
        case Op::ReverseBits:
            return reverseBits(a);
        case Op::FirstBitLow:
            return lowestBit(a);
        case Op::FirstBitHigh:
            return highestBit(a);
        default:
            return a;
    }
}

uint32_t divide(Scalar scalar, uint32_t a, uint32_t b, bool safe, bool remainder) {
    if (safe && b == 0) return 0;  // only once it has run out of steps
    if (scalar == Scalar::Uint) {
        if (!safe) b |= 1;
        return remainder ? a % b : a / b;
    }
    if (!safe) b = (b & ~1u) | 2;
    const int32_t x = asSigned(a);
    const int32_t y = asSigned(b);
    return asUnsigned(remainder ? x % y : x / y);
}

uint32_t binary(Op op, Scalar scalar, uint32_t a, uint32_t b, bool safe) {
    const bool isSigned = scalar == Scalar::Int;
    const bool less = isSigned ? asSigned(a) < asSigned(b) : a < b;
    switch (op) {
        case Op::Add:
            return a + b;
        case Op::Subtract:
            return a - b;
        case Op::Multiply:
            return a * b;
        case Op::SmallAdd:
            return shiftSigned(a, 2) + shiftSigned(b, 2);
        case Op::SmallSubtract:
            return shiftSigned(a, 2) - shiftSigned(b, 2);
        case Op::SmallMultiply:
            return shiftSigned(a, 17) * shiftSigned(b, 17);
        case Op::Divide:
            return divide(scalar, a, b, safe, false);
        case Op::Remainder:
            return divide(scalar, a, b, safe, true);
        case Op::And:
        case Op::BothTrue:
            return a & b;
        case Op::Or:
        case Op::EitherTrue:
            return a | b;
        case Op::Xor:
            return a ^ b;
        case Op::ShiftLeft:
            return a << (b & 31);
        case Op::ShiftRight:
            return isSigned ? shiftSigned(a, b & 31) : a >> (b & 31);
        case Op::Min:
            return less ? a : b;
        case Op::Max:
            return less ? b : a;
        case Op::Less:
            return less ? 1 : 0;
        case Op::LessEqual:
            return less || a == b ? 1 : 0;
        case Op::Greater:
            return less || a == b ? 0 : 1;
        case Op::GreaterEqual:
            return less ? 0 : 1;
        case Op::Equal:
            return a == b ? 1 : 0;
        case Op::NotEqual:
            return a != b ? 1 : 0;
        default:
            return 0;
    }
}

// every value is a flat run of words
class Thread {
public:
    Thread(const Program& program, const std::vector<std::vector<uint32_t>>& offsets,
           const uint32_t* input, uint32_t* output)
        : program_(program), offsets_(offsets), input_(input), output_(output) {}

    bool run() {
        const size_t main = program_.functions.size() - 1;
        Frame frame{program_.functions[main], offsets_[main], Words(offsets_[main].back())};
        Value ignored;
        block(frame, program_.functions[main].body, &ignored);
        return steps_ < kMaxSteps;
    }

private:
    struct Frame {
        const Function& function;
        const std::vector<uint32_t>& offsets;
        Words words;
    };

    uint32_t words(uint32_t type) const { return program_.types[type].words; }

    uint32_t fieldOffset(const Type& type, uint32_t field) const {
        uint32_t offset = 0;
        for (uint32_t i = 0; i < field; ++i) offset += words(type.fields[i]);
        return offset;
    }

    uint32_t itemOffset(Frame& frame, const Expr& expr) {
        const Type& type = typeOf(program_, expr.args[0]);
        if (expr.kind == ExprKind::Field) return fieldOffset(type, expr.value);
        return eval(frame, expr.args[1])[0] % type.count * words(expr.type);
    }

    uint32_t place(Frame& frame, const Expr& expr) {
        if (expr.kind == ExprKind::Variable) return frame.offsets[expr.value];
        const uint32_t base = place(frame, expr.args[0]);
        return base + itemOffset(frame, expr);
    }

    void store(Frame& frame, const Expr& target, const Value& value) {
        if (target.kind == ExprKind::Swizzle) {
            const uint32_t base = place(frame, target.args[0]);
            for (uint32_t i = 0; i < words(target.type); ++i) {
                frame.words[base + ((target.value >> (i * 2)) & 3)] = value[i];
            }
            return;
        }
        const uint32_t base = place(frame, target);
        std::copy_n(value.begin(), words(target.type), frame.words.begin() + base);
    }

    Value construct(Frame& frame, const Expr& expr) {
        Value out = {};
        const uint32_t count = words(expr.type);
        uint32_t at = 0;
        for (const Expr& arg : expr.args) {
            const Value part = eval(frame, arg);
            for (uint32_t i = 0; i < words(arg.type); ++i) out[at++] = part[i];
        }
        if (at == 1) std::fill_n(out.begin(), count, out[0]);
        return out;
    }

    Value call(Frame& frame, const Expr& expr) {
        const Function& function = program_.functions[expr.value];
        const std::vector<uint32_t>& offsets = offsets_[expr.value];
        Frame inner{function, offsets, Words(offsets.back())};
        for (size_t i = 0; i < expr.args.size(); ++i) {
            const Value value = eval(frame, expr.args[i]);
            std::copy_n(value.begin(), words(expr.args[i].type), inner.words.begin() + offsets[i]);
        }
        Value result = {};
        block(inner, function.body, &result);
        if (function.changesFirst) {
            Value changed;
            std::copy_n(inner.words.begin(), words(expr.args[0].type), changed.begin());
            store(frame, expr.args[0], changed);
        }
        return result;
    }

    Value eval(Frame& frame, const Expr& expr) {
        Value out = {};
        if (++steps_ >= kMaxSteps) return out;
        const uint32_t count = words(expr.type);
        switch (expr.kind) {
            case ExprKind::Literal:
                out[0] = expr.value;
                break;
            case ExprKind::Input:
                out[0] = input_[expr.value];
                break;
            case ExprKind::Variable:
            case ExprKind::Field:
            case ExprKind::Index:
                if (isPlace(expr)) {
                    std::copy_n(frame.words.begin() + place(frame, expr), count, out.begin());
                } else {
                    const Value base = eval(frame, expr.args[0]);
                    std::copy_n(base.begin() + itemOffset(frame, expr), count, out.begin());
                }
                break;
            case ExprKind::Swizzle: {
                const Value base = eval(frame, expr.args[0]);
                for (uint32_t i = 0; i < count; ++i) out[i] = base[(expr.value >> (i * 2)) & 3];
                break;
            }
            case ExprKind::Unary: {
                const Value a = eval(frame, expr.args[0]);
                const Type& type = typeOf(program_, expr.args[0]);
                if (expr.op == Op::Any || expr.op == Op::All) {
                    const auto isSet = [](uint32_t word) { return word != 0; };
                    const auto* end = a.data() + type.count;
                    out[0] = (expr.op == Op::Any ? std::any_of(a.data(), end, isSet)
                                                 : std::all_of(a.data(), end, isSet))
                                 ? 1
                                 : 0;
                    break;
                }
                for (uint32_t i = 0; i < count; ++i) out[i] = unary(expr.op, type.scalar, a[i]);
                break;
            }
            case ExprKind::Binary: {
                const Value a = eval(frame, expr.args[0]);
                const Value b = eval(frame, expr.args[1]);
                const Scalar scalar = typeOf(program_, expr.args[0]).scalar;
                const bool safe = safeDivisor(expr.args[1]);
                for (uint32_t i = 0; i < count; ++i) {
                    out[i] = binary(expr.op, scalar, a[i], b[i], safe);
                }
                break;
            }
            case ExprKind::Select: {
                const Value condition = eval(frame, expr.args[0]);
                const Value a = eval(frame, expr.args[1]);
                const Value b = eval(frame, expr.args[2]);
                const bool each = typeOf(program_, expr.args[0]).count > 1;
                for (uint32_t i = 0; i < count; ++i) {
                    out[i] = condition[each ? i : 0] != 0 ? a[i] : b[i];
                }
                break;
            }
            case ExprKind::Convert:
                out = eval(frame, expr.args[0]);
                if (typeOf(program_, expr).scalar == Scalar::Bool) {
                    for (uint32_t i = 0; i < count; ++i) out[i] = out[i] != 0 ? 1 : 0;
                }
                break;
            case ExprKind::Construct:
                return construct(frame, expr);
            case ExprKind::Call:
                return call(frame, expr);
        }
        return out;
    }

    void assign(Frame& frame, const Stmt& stmt) {
        Value value = eval(frame, stmt.exprs[1]);
        if (stmt.op != Op::None) {
            const Value old = eval(frame, stmt.exprs[0]);
            const Type& type = typeOf(program_, stmt.exprs[0]);
            for (uint32_t i = 0; i < type.words; ++i) {
                value[i] = binary(stmt.op, type.scalar, old[i], value[i], false);
            }
        }
        store(frame, stmt.exprs[0], value);
    }

    Flow loop(Frame& frame, const Stmt& stmt, Value* result) {
        uint32_t& counter = frame.words[frame.offsets[stmt.variable]];
        counter = 0;
        bool first = stmt.kind == StmtKind::DoWhile;
        while (first || (counter < stmt.count &&
                         (stmt.exprs.empty() || eval(frame, stmt.exprs[0])[0] != 0))) {
            first = false;
            if (++steps_ >= kMaxSteps) return Flow::Return;
            if (stmt.kind != StmtKind::For) ++counter;
            const Flow flow = block(frame, stmt.body, result);
            if (flow == Flow::Return) return flow;
            if (flow == Flow::Break) break;
            if (stmt.kind == StmtKind::For) ++counter;
        }
        return Flow::Next;
    }

    Flow choose(Frame& frame, const Stmt& stmt, Value* result) {
        const uint32_t value = eval(frame, stmt.exprs[0])[0];
        const Block& cases = stmt.body;
        auto found = std::find_if(cases.begin(), cases.end(), [&](const Stmt& item) {
            return std::find(item.labels.begin(), item.labels.end(), value) != item.labels.end();
        });
        if (found == cases.end()) {
            found = std::find_if(cases.begin(), cases.end(),
                                 [](const Stmt& item) { return item.labels.empty(); });
        }
        for (; found != cases.end(); ++found) {
            const Flow flow = block(frame, found->body, result);
            if (flow == Flow::Break) return Flow::Next;
            if (flow != Flow::Next) return flow;
            if (!found->fallsThrough) break;
        }
        return Flow::Next;
    }

    Flow block(Frame& frame, const Block& statements, Value* result) {
        for (const Stmt& stmt : statements) {
            if (++steps_ >= kMaxSteps) return Flow::Return;
            Flow flow = Flow::Next;
            switch (stmt.kind) {
                case StmtKind::Declare: {
                    const Value value = eval(frame, stmt.exprs[0]);
                    const uint32_t count = words(stmt.exprs[0].type);
                    std::copy_n(value.begin(), count,
                                frame.words.begin() + frame.offsets[stmt.variable]);
                    break;
                }
                case StmtKind::Assign:
                    assign(frame, stmt);
                    break;
                case StmtKind::If: {
                    const bool yes = eval(frame, stmt.exprs[0])[0] != 0;
                    flow = block(frame, yes ? stmt.body : stmt.other, result);
                    break;
                }
                case StmtKind::For:
                case StmtKind::While:
                case StmtKind::DoWhile:
                    flow = loop(frame, stmt, result);
                    break;
                case StmtKind::Switch:
                    flow = choose(frame, stmt, result);
                    break;
                case StmtKind::Break:
                    return Flow::Break;
                case StmtKind::Continue:
                    return Flow::Continue;
                case StmtKind::Return:
                    *result = eval(frame, stmt.exprs[0]);
                    return Flow::Return;
                case StmtKind::Output:
                    output_[stmt.count] = eval(frame, stmt.exprs[0])[0] +
                                          (stmt.op == Op::Add ? output_[stmt.count] : 0);
                    break;
                case StmtKind::Case:
                    break;
            }
            if (flow != Flow::Next) return flow;
        }
        return Flow::Next;
    }

    const Program& program_;
    const std::vector<std::vector<uint32_t>>& offsets_;
    const uint32_t* input_;
    uint32_t* output_;
    uint32_t steps_ = 0;
};

}

bool evaluate(const Program& program, const Words& input, Words* output) {
    std::vector<std::vector<uint32_t>> offsets;  // of each variable, then the total
    for (const Function& function : program.functions) {
        std::vector<uint32_t>& list = offsets.emplace_back(1);
        for (const Variable& variable : function.variables) {
            list.push_back(list.back() + program.types[variable.type].words);
        }
    }
    output->assign(size_t{kThreads} * kOutputs, 0);
    for (size_t i = 0; i < kThreads; ++i) {
        Thread thread(program, offsets, &input[i * kInputs], &(*output)[i * kOutputs]);
        if (!thread.run()) return false;
    }
    return true;
}

}
