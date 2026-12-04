//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include "detail/conv/formula.hpp"

#include <mdf/error.hpp>

#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>

namespace mdf::detail {

namespace {

enum Func : std::uint8_t
{
    FAbs,
    FSqrt,
    FExp,
    FLn,
    FLog10,
    FSin,
    FCos,
    FTan,
    FAsin,
    FAcos,
    FAtan,
    FSinh,
    FCosh,
    FTanh,
    FFloor,
    FCeil,
    FPow,
    FAtan2,
    FMin,
    FMax,
};

struct FunctionInfo
{
    std::string_view name;
    std::uint8_t arity;
    Func id;
};

constexpr std::array functions{
    FunctionInfo{"abs", 1, FAbs},     FunctionInfo{"sqrt", 1, FSqrt}, FunctionInfo{"exp", 1, FExp},
    FunctionInfo{"ln", 1, FLn},       FunctionInfo{"log", 1, FLog10}, FunctionInfo{"log10", 1, FLog10},
    FunctionInfo{"sin", 1, FSin},     FunctionInfo{"cos", 1, FCos},   FunctionInfo{"tan", 1, FTan},
    FunctionInfo{"asin", 1, FAsin},   FunctionInfo{"acos", 1, FAcos}, FunctionInfo{"atan", 1, FAtan},
    FunctionInfo{"sinh", 1, FSinh},   FunctionInfo{"cosh", 1, FCosh}, FunctionInfo{"tanh", 1, FTanh},
    FunctionInfo{"floor", 1, FFloor}, FunctionInfo{"ceil", 1, FCeil}, FunctionInfo{"pow", 2, FPow},
    FunctionInfo{"atan2", 2, FAtan2}, FunctionInfo{"min", 2, FMin},   FunctionInfo{"max", 2, FMax},
};

struct BinaryOp
{
    std::string_view token;
    int precedence;
    Formula::Op op;
};

// Longer tokens first so that "<<" is not read as "<".
constexpr std::array binary_ops{
    BinaryOp{"||", 1, Formula::Op::LogicalOr}, BinaryOp{"&&", 2, Formula::Op::LogicalAnd},
    BinaryOp{"<<", 8, Formula::Op::ShiftLeft}, BinaryOp{">>", 8, Formula::Op::ShiftRight},
    BinaryOp{"<=", 7, Formula::Op::LessEqual}, BinaryOp{">=", 7, Formula::Op::GreaterEqual},
    BinaryOp{"==", 6, Formula::Op::Equal},     BinaryOp{"!=", 6, Formula::Op::NotEqual},
    BinaryOp{"|", 3, Formula::Op::BitOr},      BinaryOp{"^", 4, Formula::Op::BitXor},
    BinaryOp{"&", 5, Formula::Op::BitAnd},     BinaryOp{"<", 7, Formula::Op::Less},
    BinaryOp{">", 7, Formula::Op::Greater},    BinaryOp{"+", 9, Formula::Op::Add},
    BinaryOp{"-", 9, Formula::Op::Subtract},   BinaryOp{"*", 10, Formula::Op::Multiply},
    BinaryOp{"/", 10, Formula::Op::Divide},    BinaryOp{"%", 10, Formula::Op::Modulo},
};

bool IsIdentStart(char c) noexcept
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

bool IsIdentChar(char c) noexcept
{
    return IsIdentStart(c) || (c >= '0' && c <= '9');
}

bool IsDigit(char c) noexcept
{
    return c >= '0' && c <= '9';
}

/// Saturating conversion for bitwise operators.
std::uint64_t ToBits(double v) noexcept
{
    if (std::isnan(v)) {
        return 0;
    }
    if (v >= 9.2233720368547758e18) {
        return static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    }
    if (v <= -9.2233720368547758e18) {
        return static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::min());
    }
    return static_cast<std::uint64_t>(static_cast<std::int64_t>(v));
}

double FromBits(std::uint64_t bits) noexcept
{
    return static_cast<double>(static_cast<std::int64_t>(bits));
}

} // namespace

class FormulaParser
{
public:
    explicit FormulaParser(std::string_view text) : m_text(text) {}

    Formula Run()
    {
        Formula f;
        f.m_text = std::string(m_text);
        m_formula = &f;
        f.m_root = ParseExpression(1);
        SkipSpace();
        if (m_pos != m_text.size()) {
            Fail("unexpected character");
        }
        return f;
    }

private:
    [[noreturn]] void Fail(std::string_view message) const
    {
        throw Error(errc::FormatError,
                    std::format("invalid formula \"{}\": {} at position {}", m_text, message, m_pos));
    }

    std::int32_t Add(const Formula::Node& node)
    {
        m_formula->m_nodes.push_back(node);
        return static_cast<std::int32_t>(m_formula->m_nodes.size() - 1U);
    }

    void SkipSpace() noexcept
    {
        while (m_pos < m_text.size() &&
               (m_text[m_pos] == ' ' || m_text[m_pos] == '\t' || m_text[m_pos] == '\r' || m_text[m_pos] == '\n')) {
            ++m_pos;
        }
    }

    bool Match(std::string_view token)
    {
        SkipSpace();
        if (m_text.substr(m_pos).starts_with(token)) {
            m_pos += token.size();
            return true;
        }
        return false;
    }

    void Expect(char c)
    {
        if (!Match(std::string_view(&c, 1))) {
            Fail(std::format("expected '{}'", c));
        }
    }

    const BinaryOp* PeekBinary()
    {
        SkipSpace();
        const auto rest = m_text.substr(m_pos);
        for (const auto& op : binary_ops) {
            if (rest.starts_with(op.token)) {
                return &op;
            }
        }
        return nullptr;
    }

    std::int32_t ParseExpression(int min_precedence)
    {
        if (++m_depth > max_depth) {
            Fail("expression nested too deeply");
        }
        std::int32_t lhs = ParseUnary();
        while (const BinaryOp* op = PeekBinary()) {
            if (op->precedence < min_precedence) {
                break;
            }
            m_pos += op->token.size();
            const std::int32_t rhs = ParseExpression(op->precedence + 1);
            lhs = Add({op->op, 0.0, 0, lhs, rhs});
        }
        --m_depth;
        return lhs;
    }

    std::int32_t ParseUnary()
    {
        if (Match("-")) {
            return Add({Formula::Op::Negate, 0.0, 0, ParseUnary(), -1});
        }
        if (Match("+")) {
            return Add({Formula::Op::Plus, 0.0, 0, ParseUnary(), -1});
        }
        SkipSpace();
        if (m_text.substr(m_pos).starts_with("!") && !m_text.substr(m_pos).starts_with("!=")) {
            ++m_pos;
            return Add({Formula::Op::Not, 0.0, 0, ParseUnary(), -1});
        }
        if (Match("~")) {
            return Add({Formula::Op::BitNot, 0.0, 0, ParseUnary(), -1});
        }
        return ParsePrimary();
    }

    std::int32_t ParsePrimary()
    {
        SkipSpace();
        if (m_pos >= m_text.size()) {
            Fail("unexpected end of formula");
        }
        const char c = m_text[m_pos];
        if (c == '(') {
            ++m_pos;
            const std::int32_t inner = ParseExpression(1);
            Expect(')');
            return inner;
        }
        if (IsDigit(c) || c == '.') {
            return Add({Formula::Op::Constant, ParseNumber(), 0, -1, -1});
        }
        if (IsIdentStart(c)) {
            const std::size_t start = m_pos;
            while (m_pos < m_text.size() && IsIdentChar(m_text[m_pos])) {
                ++m_pos;
            }
            const auto name = m_text.substr(start, m_pos - start);
            if (name == "X" || name == "x" || name == "X1" || name == "x1") {
                return Add({Formula::Op::Variable, 0.0, 0, -1, -1});
            }
            return ParseCall(name);
        }
        Fail("unexpected character");
    }

    std::int32_t ParseCall(std::string_view name)
    {
        const FunctionInfo* info = nullptr;
        for (const auto& f : functions) {
            if (f.name == name) {
                info = &f;
            }
        }
        if (info == nullptr) {
            m_pos -= name.size();
            Fail(std::format("unknown identifier '{}'", name));
        }
        Expect('(');
        const std::int32_t a = ParseExpression(1);
        std::int32_t b = -1;
        if (info->arity == 2) {
            Expect(',');
            b = ParseExpression(1);
        }
        Expect(')');
        return Add({info->arity == 1 ? Formula::Op::Call1 : Formula::Op::Call2, 0.0, info->id, a, b});
    }

    double ParseNumber()
    {
        const char* begin = m_text.data() + m_pos;
        const char* end = m_text.data() + m_text.size();
        if (m_text.substr(m_pos).starts_with("0x") || m_text.substr(m_pos).starts_with("0X")) {
            std::uint64_t v = 0;
            const auto [ptr, ec] = std::from_chars(begin + 2, end, v, 16);
            if (ec != std::errc{} || ptr == begin + 2) {
                Fail("invalid hexadecimal number");
            }
            m_pos += static_cast<std::size_t>(ptr - begin);
            return static_cast<double>(v);
        }
        double v = 0.0;
        const auto [ptr, ec] = std::from_chars(begin, end, v);
        if (ec != std::errc{} || ptr == begin) {
            Fail("invalid number");
        }
        m_pos += static_cast<std::size_t>(ptr - begin);
        return v;
    }

    static constexpr int max_depth = 256;

    std::string_view m_text;
    std::size_t m_pos = 0;
    int m_depth = 0;
    Formula* m_formula = nullptr;
};

Formula Formula::Parse(std::string_view text)
{
    return FormulaParser(text).Run();
}

double Formula::Evaluate(double x) const noexcept
{
    return Eval(m_root, x);
}

double Formula::Eval(std::int32_t index, double x) const noexcept
{
    const Node& n = m_nodes[static_cast<std::size_t>(index)];
    const auto a = [&] { return Eval(n.lhs, x); };
    const auto b = [&] { return Eval(n.rhs, x); };
    const auto boolean = [](bool v) { return v ? 1.0 : 0.0; };

    switch (n.op) {
    case Op::Constant:
        return n.value;
    case Op::Variable:
        return x;
    case Op::Negate:
        return -a();
    case Op::Plus:
        return a();
    case Op::Not:
        return boolean(a() == 0.0);
    case Op::BitNot:
        return FromBits(~ToBits(a()));
    case Op::Add:
        return a() + b();
    case Op::Subtract:
        return a() - b();
    case Op::Multiply:
        return a() * b();
    case Op::Divide:
        return a() / b();
    case Op::Modulo:
        return std::fmod(a(), b());
    case Op::ShiftLeft:
        return FromBits(ToBits(a()) << (ToBits(b()) & 63U));
    case Op::ShiftRight:
        return FromBits(static_cast<std::uint64_t>(static_cast<std::int64_t>(ToBits(a())) >> (ToBits(b()) & 63U)));
    case Op::Less:
        return boolean(a() < b());
    case Op::LessEqual:
        return boolean(a() <= b());
    case Op::Greater:
        return boolean(a() > b());
    case Op::GreaterEqual:
        return boolean(a() >= b());
    case Op::Equal:
        return boolean(a() == b());
    case Op::NotEqual:
        return boolean(a() != b());
    case Op::BitAnd:
        return FromBits(ToBits(a()) & ToBits(b()));
    case Op::BitXor:
        return FromBits(ToBits(a()) ^ ToBits(b()));
    case Op::BitOr:
        return FromBits(ToBits(a()) | ToBits(b()));
    case Op::LogicalAnd:
        return boolean(a() != 0.0 && b() != 0.0);
    case Op::LogicalOr:
        return boolean(a() != 0.0 || b() != 0.0);
    case Op::Call1:
        switch (n.func) {
        case FAbs:
            return std::fabs(a());
        case FSqrt:
            return std::sqrt(a());
        case FExp:
            return std::exp(a());
        case FLn:
            return std::log(a());
        case FLog10:
            return std::log10(a());
        case FSin:
            return std::sin(a());
        case FCos:
            return std::cos(a());
        case FTan:
            return std::tan(a());
        case FAsin:
            return std::asin(a());
        case FAcos:
            return std::acos(a());
        case FAtan:
            return std::atan(a());
        case FSinh:
            return std::sinh(a());
        case FCosh:
            return std::cosh(a());
        case FTanh:
            return std::tanh(a());
        case FFloor:
            return std::floor(a());
        case FCeil:
            return std::ceil(a());
        default:
            return std::numeric_limits<double>::quiet_NaN();
        }
    case Op::Call2:
        switch (n.func) {
        case FPow:
            return std::pow(a(), b());
        case FAtan2:
            return std::atan2(a(), b());
        case FMin:
            return std::fmin(a(), b());
        case FMax:
            return std::fmax(a(), b());
        default:
            return std::numeric_limits<double>::quiet_NaN();
        }
    }
    return std::numeric_limits<double>::quiet_NaN();
}

} // namespace mdf::detail
