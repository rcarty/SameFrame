#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace hunt {

constexpr uint32_t kGroupThreads = 64;
constexpr uint32_t kGroups = 2;
constexpr uint32_t kThreads = kGroupThreads * kGroups;
constexpr uint32_t kInputs = 8;     // words for each thread
constexpr uint32_t kOutputs = 16;   // words for each thread
constexpr uint32_t kMaxWords = 32;  // in one value

using Words = std::vector<uint32_t>;

enum class Scalar : uint8_t { Bool, Int, Uint };
enum class TypeKind : uint8_t { Scalar, Vector, Array, Struct };

struct Type {
    TypeKind kind = TypeKind::Scalar;
    Scalar scalar = Scalar::Uint;
    uint32_t count = 1;            // of components or items
    uint32_t item = 0;             // the type in an array
    std::vector<uint32_t> fields;  // the types in a struct
    uint32_t words = 1;
};

// scalars and vectors come first in every program, and are never aggregates
constexpr uint32_t kPlainTypes = 12;
uint32_t plainType(Scalar scalar, uint32_t count = 1);
std::vector<Type> plainTypes();

enum class Op : uint8_t {
    None,
    // one value
    Negate,
    Complement,
    Not,
    Abs,
    CountBits,
    ReverseBits,
    FirstBitLow,
    FirstBitHigh,
    Any,
    All,
    // two values
    Add,
    Subtract,
    Multiply,
    SmallAdd,  // signed, on values shifted down so they can't overflow
    SmallSubtract,
    SmallMultiply,
    Divide,
    Remainder,
    And,
    Or,
    Xor,
    ShiftLeft,
    ShiftRight,
    Min,
    Max,
    Less,
    LessEqual,
    Greater,
    GreaterEqual,
    Equal,
    NotEqual,
    BothTrue,
    EitherTrue,
};

enum class ExprKind : uint8_t {
    Literal,    // value
    Variable,   // value is its index
    Input,      // value is which word
    Field,      // value is which field
    Index,      // args are the array or vector, and the index
    Swizzle,    // value has 2 bits for each component
    Unary,      // op
    Binary,     // op
    Select,     // args are the condition, and the two choices
    Convert,    // to the same number of components
    Construct,  // no args means all zero, and one scalar fills a vector
    Call,       // value is the function
};

struct Expr {
    ExprKind kind = ExprKind::Literal;
    Op op = Op::None;
    uint32_t type = 0;
    uint32_t value = 0;
    std::vector<Expr> args;
};

enum class StmtKind : uint8_t {
    Declare,  // variable = exprs[0], where a call can change its first argument
    Assign,   // exprs[0] = exprs[1], through op
    If,       // exprs[0], body, other
    For,      // variable goes from 0 to count, while exprs[0] if there is one
    While,    // the same, but adds 1 at the start
    DoWhile,  // the same, but always runs once
    Switch,   // exprs[0], and body is all cases
    Case,     // labels and body
    Break,
    Continue,
    Return,  // exprs[0]
    Output,  // output[count] = exprs[0], or += if op is Add
};

struct Stmt {
    StmtKind kind = StmtKind::Break;
    Op op = Op::None;
    uint32_t variable = 0;
    uint32_t count = 0;
    std::vector<Expr> exprs;
    std::vector<Stmt> body;
    std::vector<Stmt> other;
    std::vector<uint32_t> labels;  // none means default
    bool fallsThrough = false;
};

using Block = std::vector<Stmt>;

enum class Storage : uint8_t { Local, Static, Scratch };

struct Variable {
    uint32_t type = 0;
    Storage storage = Storage::Local;
    bool readOnly = false;
    uint32_t limit = 0;  // a for loop's variable stays under this
};

// the first variables are its parameters
struct Function {
    std::vector<Variable> variables;
    uint32_t parameters = 0;
    bool changesFirst = false;  // the first parameter is inout
    bool method = false;        // of the first parameter's struct
    uint32_t returns = 0;
    Block body;
};

// functions only call earlier ones, and the last is main
struct Program {
    std::vector<Type> types;
    std::vector<Function> functions;
};

const Type& typeOf(const Program& program, const Expr& expr);
bool isPlain(uint32_t type);
void countWords(Program* program);

// whether it can be used as it is, or needs a guard around it
bool safeDivisor(const Expr& expr);
bool safeIndex(const Function& function, const Expr& index, uint32_t count);

// a variable, or part of one
bool isPlace(const Expr& expr);

// checks scopes and jumps, for programs that have had bits taken out
bool isValid(const Program& program);

std::string printProgram(const Program& program);

// false if it runs for too long
bool evaluate(const Program& program, const Words& input, Words* output);

}
