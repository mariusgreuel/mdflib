//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include "detail/conv/converter.hpp"

#include <mdf/error.hpp>

#include "detail/diagnostics.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace mdf::detail {

namespace {

/// Bound for nested scale conversions; cycles are not allowed by the spec but
/// must not hang the reader.
constexpr int max_depth = 16;

constexpr double nan = std::numeric_limits<double>::quiet_NaN();

std::uint64_t ToBits(double v) noexcept
{
    if (!(v >= 0.0)) { // negative or NaN
        return v < 0.0 && v >= -9.2233720368547758e18 ? static_cast<std::uint64_t>(static_cast<std::int64_t>(v)) : 0U;
    }
    if (v >= 1.8446744073709552e19) {
        return std::numeric_limits<std::uint64_t>::max();
    }
    return static_cast<std::uint64_t>(v);
}

} // namespace

Converter::Converter(const model::File& file, model::Index index, bool integer_input, const Diagnostics& diagnostics)
    : m_file(&file), m_root(index), m_integerInput(integer_input)
{
    if (index != model::no_index) {
        Compile(index, diagnostics, 0);
    }
}

void Converter::Compile(model::Index index, const Diagnostics& diagnostics, int depth)
{
    if (depth > max_depth || index >= m_file->conversions.size()) {
        return;
    }
    const auto& cc = m_file->conversions[index];
    switch (cc.type) {
    case ConversionType::ValueToText:
    case ConversionType::RangeToText:
    case ConversionType::TextToText:
    case ConversionType::BitfieldText:
        m_numeric = false;
        break;
    case ConversionType::Algebraic:
        if (!m_formulas.contains(index)) {
            std::shared_ptr<const Formula> formula;
            const auto* text = cc.refs.empty() ? nullptr : std::get_if<std::string>(&cc.refs[0]);
            if (text == nullptr) {
                diagnostics.Warning({"CC", cc.fileOffset}, "algebraic conversion without formula");
            } else {
                try {
                    formula = std::make_shared<const Formula>(Formula::Parse(*text));
                } catch (const Error& e) {
                    diagnostics.Warning({"CC", cc.fileOffset}, "{}", e.what());
                }
            }
            m_formulas.emplace(index, std::move(formula));
        }
        break;
    default:
        break;
    }
    for (const auto& ref : cc.refs) {
        if (const auto* nested = std::get_if<model::Index>(&ref)) {
            Compile(*nested, diagnostics, depth + 1);
        }
    }
}

double Converter::ToDouble(double raw) const
{
    if (m_root == model::no_index) {
        return raw;
    }
    const auto& cc = m_file->conversions[m_root];
    if (cc.type == ConversionType::Linear && cc.values.size() >= 2) {
        return cc.values[0] + cc.values[1] * raw;
    }
    const auto result = Eval(m_root, raw, 0);
    if (const auto* d = std::get_if<double>(&result)) {
        return *d;
    }
    return nan;
}

void Converter::ToDoubleBulk(const double* raw, double* out, std::size_t count) const
{
    if (m_root == model::no_index) {
        if (raw != out) {
            std::copy(raw, raw + count, out);
        }
        return;
    }
    const auto& cc = m_file->conversions[m_root];
    if (cc.type == ConversionType::Identity) {
        if (raw != out) {
            std::copy(raw, raw + count, out);
        }
        return;
    }
    if (cc.type == ConversionType::Linear && cc.values.size() >= 2) {
        const double offset = cc.values[0];
        const double factor = cc.values[1];
        for (std::size_t i = 0; i < count; ++i) {
            out[i] = offset + factor * raw[i];
        }
        return;
    }
    for (std::size_t i = 0; i < count; ++i) {
        out[i] = ToDouble(raw[i]);
    }
}

ConvertedValue Converter::Convert(double raw) const
{
    if (m_root == model::no_index) {
        return raw;
    }
    return Eval(m_root, raw, 0);
}

ConvertedValue Converter::Convert(std::string_view raw) const
{
    if (m_root == model::no_index) {
        return std::string(raw);
    }
    return EvalText(m_root, raw, 0);
}

ConvertedValue Converter::EvalRef(const model::ConversionRef& ref, double raw, int depth) const
{
    if (const auto* text = std::get_if<std::string>(&ref)) {
        return *text;
    }
    if (const auto* nested = std::get_if<model::Index>(&ref)) {
        return Eval(*nested, raw, depth + 1);
    }
    return std::monostate{}; // NIL: result undefined (not a 1:1 conversion)
}

ConvertedValue Converter::Eval(model::Index index, double raw, int depth) const
{
    if (depth > max_depth || index >= m_file->conversions.size()) {
        return std::monostate{};
    }
    const auto& cc = m_file->conversions[index];
    const auto& v = cc.values;

    switch (cc.type) {
    case ConversionType::Identity:
        return raw;

    case ConversionType::Linear:
        if (v.size() < 2) {
            return std::monostate{};
        }
        return v[0] + v[1] * raw;

    case ConversionType::Rational:
        if (v.size() < 6) {
            return std::monostate{};
        }
        return (v[0] * raw * raw + v[1] * raw + v[2]) / (v[3] * raw * raw + v[4] * raw + v[5]);

    case ConversionType::Algebraic: {
        const auto it = m_formulas.find(index);
        if (it == m_formulas.end() || !it->second) {
            return nan;
        }
        return it->second->Evaluate(raw);
    }

    case ConversionType::TableInterpolated:
    case ConversionType::Table: {
        const std::size_t n = v.size() / 2U;
        if (n == 0) {
            return std::monostate{};
        }
        const auto key = [&](std::size_t i) { return v[2U * i]; };
        const auto val = [&](std::size_t i) { return v[2U * i + 1U]; };
        if (std::isnan(raw)) {
            return nan;
        }
        if (raw <= key(0)) {
            return val(0);
        }
        if (raw >= key(n - 1U)) {
            return val(n - 1U);
        }
        // Find i with key(i) <= raw < key(i + 1).
        std::size_t lo = 0;
        std::size_t hi = n - 1U;
        while (hi - lo > 1U) {
            const std::size_t mid = lo + (hi - lo) / 2U;
            (key(mid) <= raw ? lo : hi) = mid;
        }
        if (cc.type == ConversionType::TableInterpolated) {
            const double k0 = key(lo);
            const double k1 = key(hi);
            return val(lo) + (val(hi) - val(lo)) * (raw - k0) / (k1 - k0);
        }
        if (cc.stepTable) {
            return val(lo); // MDF 3: next lower key
        }
        // Nearest key; on a tie the lower one.
        return (raw - key(lo)) > (key(hi) - raw) ? val(hi) : val(lo);
    }

    case ConversionType::Polynomial: {
        if (v.size() < 6) {
            return std::monostate{};
        }
        // P6 is only applied to values above P6/2 - 1 (two's complement correction).
        const double p6 = v[5] != 0.0 && raw > v[5] / 2.0 - 1.0 ? v[5] : 0.0;
        const double x = raw - v[4] - p6;
        return (v[1] - v[3] * x) / (v[2] * x - v[0]);
    }

    case ConversionType::Exponential:
    case ConversionType::Logarithmic: {
        if (v.size() < 7) {
            return std::monostate{};
        }
        const auto f = [&](double a) { return cc.type == ConversionType::Exponential ? std::log(a) : std::exp(a); };
        const double x = raw - v[6];
        if (v[3] == 0.0) {
            return f((x * v[5] - v[2]) / v[0]) / v[1];
        }
        if (v[0] == 0.0) {
            return f((v[2] / x - v[5]) / v[3]) / v[4];
        }
        return nan; // only defined for P4 = 0 or P1 = 0
    }

    case ConversionType::ValueRangeToValue: {
        if (v.empty()) {
            return std::monostate{};
        }
        const std::size_t n = (v.size() - 1U) / 3U;
        for (std::size_t i = 0; i < n; ++i) {
            const double min = v[3U * i];
            const double max = v[3U * i + 1U];
            if (min <= raw && (m_integerInput ? raw <= max : raw < max)) {
                return v[3U * i + 2U];
            }
        }
        return v[3U * n];
    }

    case ConversionType::ValueToText: {
        const std::size_t n = v.size();
        for (std::size_t i = 0; i < n && i < cc.refs.size(); ++i) {
            if (raw == v[i]) {
                return EvalRef(cc.refs[i], raw, depth);
            }
        }
        return n < cc.refs.size() ? EvalRef(cc.refs[n], raw, depth) : ConvertedValue{};
    }

    case ConversionType::RangeToText: {
        const std::size_t n = v.size() / 2U;
        for (std::size_t i = 0; i < n && i < cc.refs.size(); ++i) {
            const double min = v[2U * i];
            const double max = v[2U * i + 1U];
            if (min <= raw && (m_integerInput ? raw <= max : raw < max)) {
                return EvalRef(cc.refs[i], raw, depth);
            }
        }
        return n < cc.refs.size() ? EvalRef(cc.refs[n], raw, depth) : ConvertedValue{};
    }

    case ConversionType::TextToValue:
    case ConversionType::TextToText:
        return raw; // not applicable to numeric input

    case ConversionType::BitfieldText: {
        std::string result;
        const std::uint64_t bits = ToBits(raw);
        for (std::size_t i = 0; i < cc.masks.size() && i < cc.refs.size(); ++i) {
            const auto* nested = std::get_if<model::Index>(&cc.refs[i]);
            if (nested == nullptr || *nested >= m_file->conversions.size()) {
                continue;
            }
            const auto part = Eval(*nested, static_cast<double>(bits & cc.masks[i]), depth + 1);
            const auto* text = std::get_if<std::string>(&part);
            if (text == nullptr) {
                continue; // "nothing": entry ignored
            }
            if (!result.empty()) {
                result += '|';
            }
            const auto& name = m_file->conversions[*nested].name;
            result += name.empty() ? *text : name + " = " + *text;
        }
        return result;
    }
    }
    return std::monostate{}; // unknown conversion type
}

ConvertedValue Converter::EvalText(model::Index index, std::string_view raw, int depth) const
{
    if (depth > max_depth || index >= m_file->conversions.size()) {
        return std::monostate{};
    }
    const auto& cc = m_file->conversions[index];
    const auto& v = cc.values;

    if (cc.type == ConversionType::TextToValue) {
        const std::size_t n = cc.refs.size();
        for (std::size_t i = 0; i < n && i < v.size(); ++i) {
            const auto* key = std::get_if<std::string>(&cc.refs[i]);
            if (key != nullptr && *key == raw) {
                return v[i];
            }
        }
        return n < v.size() ? ConvertedValue{v[n]} : ConvertedValue{};
    }
    if (cc.type == ConversionType::TextToText) {
        const std::size_t n = cc.refs.size() / 2U;
        const auto output = [&](const model::ConversionRef& ref) -> ConvertedValue {
            if (const auto* text = std::get_if<std::string>(&ref)) {
                return *text;
            }
            return std::string(raw); // NIL: input unchanged
        };
        for (std::size_t i = 0; i < n; ++i) {
            const auto* key = std::get_if<std::string>(&cc.refs[2U * i]);
            if (key != nullptr && *key == raw) {
                return output(cc.refs[2U * i + 1U]);
            }
        }
        return 2U * n < cc.refs.size() ? output(cc.refs[2U * n]) : ConvertedValue{std::string(raw)};
    }
    return std::string(raw); // numeric conversions do not apply to text
}

} // namespace mdf::detail
