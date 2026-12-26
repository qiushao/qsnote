#include "PlotRenderer.h"
#include <QBuffer>
#include <QColor>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QHash>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QRegularExpression>
#include <QtMath>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kE = 2.71828182845904523536;
constexpr double kTau = 2.0 * kPi;
constexpr double kPhi = 1.61803398874989484820;

double jsMod(double a, double b) {
    const double r = std::fmod(a, b);
    return std::fmod(r + b, b);
}

enum class OpCode {
    PushConst, PushX, Neg,
    Add, Sub, Mul, Div, Mod, Pow,
    Sin, Cos, Tan, Asin, Acos, Atan, Sinh, Cosh, Tanh,
    Asinh, Acosh, Atanh, Sqrt, Cbrt, Abs, Exp, Log2, Log10,
    Floor, Ceil, Round, Sign, Ln, Log, Sec, Csc, Cot,
    Min, Max, PowFn, Atan2, ModFn
};

struct FuncSpec {
    OpCode op;
    int minArgs;
    int maxArgs;
};

struct Instr {
    OpCode op = OpCode::PushConst;
    double value = 0.0;
    int argc = 0;
};

struct CompiledExpr {
    QList<Instr> code;
    bool usesX = false;
};

const QHash<QString, FuncSpec> &builtinFunctions() {
    static const QHash<QString, FuncSpec> table = {
        {QStringLiteral("sin"), {OpCode::Sin, 1, 1}},
        {QStringLiteral("cos"), {OpCode::Cos, 1, 1}},
        {QStringLiteral("tan"), {OpCode::Tan, 1, 1}},
        {QStringLiteral("asin"), {OpCode::Asin, 1, 1}},
        {QStringLiteral("acos"), {OpCode::Acos, 1, 1}},
        {QStringLiteral("atan"), {OpCode::Atan, 1, 1}},
        {QStringLiteral("sinh"), {OpCode::Sinh, 1, 1}},
        {QStringLiteral("cosh"), {OpCode::Cosh, 1, 1}},
        {QStringLiteral("tanh"), {OpCode::Tanh, 1, 1}},
        {QStringLiteral("asinh"), {OpCode::Asinh, 1, 1}},
        {QStringLiteral("acosh"), {OpCode::Acosh, 1, 1}},
        {QStringLiteral("atanh"), {OpCode::Atanh, 1, 1}},
        {QStringLiteral("sqrt"), {OpCode::Sqrt, 1, 1}},
        {QStringLiteral("cbrt"), {OpCode::Cbrt, 1, 1}},
        {QStringLiteral("abs"), {OpCode::Abs, 1, 1}},
        {QStringLiteral("exp"), {OpCode::Exp, 1, 1}},
        {QStringLiteral("log2"), {OpCode::Log2, 1, 1}},
        {QStringLiteral("log10"), {OpCode::Log10, 1, 1}},
        {QStringLiteral("floor"), {OpCode::Floor, 1, 1}},
        {QStringLiteral("ceil"), {OpCode::Ceil, 1, 1}},
        {QStringLiteral("round"), {OpCode::Round, 1, 1}},
        {QStringLiteral("sign"), {OpCode::Sign, 1, 1}},
        {QStringLiteral("ln"), {OpCode::Ln, 1, 1}},
        {QStringLiteral("log"), {OpCode::Log, 1, 1}},
        {QStringLiteral("sec"), {OpCode::Sec, 1, 1}},
        {QStringLiteral("csc"), {OpCode::Csc, 1, 1}},
        {QStringLiteral("cot"), {OpCode::Cot, 1, 1}},
        {QStringLiteral("min"), {OpCode::Min, 2, 8}},
        {QStringLiteral("max"), {OpCode::Max, 2, 8}},
        {QStringLiteral("pow"), {OpCode::PowFn, 2, 2}},
        {QStringLiteral("atan2"), {OpCode::Atan2, 2, 2}},
        {QStringLiteral("mod"), {OpCode::ModFn, 2, 2}},
    };
    return table;
}

const QHash<QString, double> &builtinConstants() {
    static const QHash<QString, double> table = {
        {QStringLiteral("pi"), kPi},
        {QStringLiteral("e"), kE},
        {QStringLiteral("tau"), kTau},
        {QStringLiteral("phi"), kPhi},
    };
    return table;
}

bool isImplicitMulStart(const QString &tok) {
    if (tok.isEmpty()) return false;
    if (tok == QLatin1String("(")) return true;
    const QChar c = tok.at(0);
    return (c >= QLatin1Char('0') && c <= QLatin1Char('9'))
        || (c >= QLatin1Char('a') && c <= QLatin1Char('z'))
        || c == QLatin1Char('_') || c == QLatin1Char('.');
}

bool operatorSpec(const QString &op, int &prec, OpCode &code) {
    if (op == QLatin1String("+")) { prec = 10; code = OpCode::Add; return true; }
    if (op == QLatin1String("-")) { prec = 10; code = OpCode::Sub; return true; }
    if (op == QLatin1String("*")) { prec = 20; code = OpCode::Mul; return true; }
    if (op == QLatin1String("/")) { prec = 20; code = OpCode::Div; return true; }
    if (op == QLatin1String("%")) { prec = 20; code = OpCode::Mod; return true; }
    if (op == QLatin1String("^")) { prec = 30; code = OpCode::Pow; return true; }
    return false;
}

bool compileExpression(const QString &source, CompiledExpr &out, QString &error) {
    if (source.size() > 500) {
        error = QStringLiteral("Expression exceeds 500 characters");
        return false;
    }
    QString text = source;
    text.replace(QChar(0x00D7), QLatin1Char('*')); // ×
    text.replace(QChar(0x00B7), QLatin1Char('*')); // ·
    text.replace(QChar(0x00F7), QLatin1Char('/')); // ÷
    text.replace(QChar(0x2212), QLatin1Char('-')); // −
    text.replace(QChar(0x2013), QLatin1Char('-')); // –
    text.replace(QChar(0x03C0), QLatin1String("pi")); // π
    text.replace(QChar(0x00B2), QLatin1String("^2")); // ²
    text.replace(QChar(0x00B3), QLatin1String("^3")); // ³
    text.replace(QLatin1String("**"), QLatin1String("^"));

    static const QRegularExpression tokenRe(
        R"re(\G(?:\s+|(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?|[a-zA-Z_][a-zA-Z_0-9]*|[+*/%^(),-]))re");
    QStringList tokens;
    qsizetype offset = 0;
    while (offset < text.size()) {
        const auto match = tokenRe.match(text, offset, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
        if (!match.hasMatch() || match.capturedStart() != offset) {
            error = QStringLiteral("Unexpected character at %1").arg(offset + 1);
            return false;
        }
        const QString piece = match.captured(0);
        offset = match.capturedEnd();
        if (!piece.at(0).isSpace()) tokens.append(piece.toLower());
    }
    if (tokens.size() > 400) {
        error = QStringLiteral("Expression is too complex");
        return false;
    }

    // Iterative Pratt parser matching simple-plot.js precedence and implicit multiplication.
    enum class FrameKind { Expr, UnaryMinus, Parens, FuncArg, InfixRhs };
    struct Frame {
        FrameKind kind = FrameKind::Expr;
        int minPrec = 0;
        OpCode op = OpCode::Add;
        QString funcName;
        int minArgs = 0;
        int maxArgs = 0;
        int argCount = 0;
    };

    QList<Frame> frames;
    frames.append({FrameKind::Expr, 0, OpCode::Add, {}, 0, 0, 0});
    bool needPrefix = true;
    qsizetype index = 0;

    auto expect = [&](const QString &tok) -> bool {
        if (index >= tokens.size() || tokens.at(index) != tok) {
            error = QStringLiteral("Expected ") + tok;
            return false;
        }
        ++index;
        return true;
    };

    while (!frames.isEmpty()) {
        if (needPrefix) {
            if (index >= tokens.size()) {
                error = QStringLiteral("Incomplete expression");
                return false;
            }
            const auto &tok = tokens.at(index++);
            const QChar c = tok.at(0);
            if ((c >= QLatin1Char('0') && c <= QLatin1Char('9')) || c == QLatin1Char('.')) {
                bool ok = false;
                const double val = tok.toDouble(&ok);
                out.code.append({OpCode::PushConst, ok ? val : std::numeric_limits<double>::quiet_NaN(), 0});
                needPrefix = false;
            } else if (tok == QLatin1String("+") || tok == QLatin1String("-")) {
                if (tok == QLatin1String("-")) {
                    frames.append({FrameKind::UnaryMinus, 0, OpCode::Neg, {}, 0, 0, 0});
                }
                frames.append({FrameKind::Expr, 25, OpCode::Add, {}, 0, 0, 0});
                needPrefix = true;
            } else if (tok == QLatin1String("(")) {
                frames.append({FrameKind::Parens, 0, OpCode::Add, {}, 0, 0, 0});
                frames.append({FrameKind::Expr, 0, OpCode::Add, {}, 0, 0, 0});
                needPrefix = true;
            } else if (tok == QLatin1String("x")) {
                out.usesX = true;
                out.code.append({OpCode::PushX, 0.0, 0});
                needPrefix = false;
            } else if (builtinConstants().contains(tok)) {
                out.code.append({OpCode::PushConst, builtinConstants().value(tok), 0});
                needPrefix = false;
            } else if (builtinFunctions().contains(tok)) {
                const auto spec = builtinFunctions().value(tok);
                if (!expect(QStringLiteral("("))) return false;
                frames.append({FrameKind::FuncArg, 0, spec.op, tok, spec.minArgs, spec.maxArgs, 0});
                frames.append({FrameKind::Expr, 0, OpCode::Add, {}, 0, 0, 0});
                needPrefix = true;
            } else {
                error = QStringLiteral("Unknown symbol: ") + tok;
                return false;
            }
            continue;
        }

        const Frame top = frames.last();
        if (top.kind == FrameKind::Expr) {
            if (index < tokens.size()) {
                const QString &tok = tokens.at(index);
                const bool implicit = isImplicitMulStart(tok);
                const QString opTok = implicit ? QStringLiteral("*") : tok;
                int prec = 0;
                OpCode opCode = OpCode::Add;
                if (operatorSpec(opTok, prec, opCode) && prec > top.minPrec) {
                    if (!implicit) ++index;
                    frames.append({FrameKind::InfixRhs, 0, opCode, {}, 0, 0, 0});
                    frames.append({FrameKind::Expr, opCode == OpCode::Pow ? prec - 1 : prec, OpCode::Add, {}, 0, 0, 0});
                    needPrefix = true;
                    continue;
                }
            }
            frames.removeLast();
        } else if (top.kind == FrameKind::UnaryMinus) {
            out.code.append({OpCode::Neg, 0.0, 0});
            frames.removeLast();
        } else if (top.kind == FrameKind::Parens) {
            if (!expect(QStringLiteral(")"))) return false;
            frames.removeLast();
        } else if (top.kind == FrameKind::InfixRhs) {
            out.code.append({top.op, 0.0, 0});
            frames.removeLast();
        } else if (top.kind == FrameKind::FuncArg) {
            auto &f = frames.last();
            ++f.argCount;
            if (index < tokens.size() && tokens.at(index) == QLatin1String(",")) {
                ++index;
                frames.append({FrameKind::Expr, 0, OpCode::Add, {}, 0, 0, 0});
                needPrefix = true;
            } else {
                if (!expect(QStringLiteral(")"))) return false;
                if (f.argCount < f.minArgs || f.argCount > f.maxArgs) {
                    error = QStringLiteral("Invalid argument count: ") + f.funcName;
                    return false;
                }
                out.code.append({f.op, 0.0, f.argCount});
                frames.removeLast();
            }
        }
    }

    if (index != tokens.size()) {
        error = QStringLiteral("Unexpected token: ") + tokens.at(index);
        return false;
    }
    return true;
}

double evaluateExpr(const CompiledExpr &expr, double x) {
    std::array<double, 512> stack{};
    int sp = 0;
    auto push = [&](double v) {
        if (sp < static_cast<int>(stack.size())) stack[static_cast<size_t>(sp++)] = v;
    };
    auto pop = [&]() -> double {
        return sp > 0 ? stack[static_cast<size_t>(--sp)] : std::numeric_limits<double>::quiet_NaN();
    };
    for (const auto &ins : expr.code) {
        switch (ins.op) {
        case OpCode::PushConst: push(ins.value); break;
        case OpCode::PushX: push(x); break;
        case OpCode::Neg: push(-pop()); break;
        case OpCode::Add: { const double b = pop(); const double a = pop(); push(a + b); break; }
        case OpCode::Sub: { const double b = pop(); const double a = pop(); push(a - b); break; }
        case OpCode::Mul: { const double b = pop(); const double a = pop(); push(a * b); break; }
        case OpCode::Div: { const double b = pop(); const double a = pop(); push(a / b); break; }
        case OpCode::Mod: { const double b = pop(); const double a = pop(); push(jsMod(a, b)); break; }
        case OpCode::Pow: { const double b = pop(); const double a = pop(); push(std::pow(a, b)); break; }
        case OpCode::Sin: push(std::sin(pop())); break;
        case OpCode::Cos: push(std::cos(pop())); break;
        case OpCode::Tan: push(std::tan(pop())); break;
        case OpCode::Asin: push(std::asin(pop())); break;
        case OpCode::Acos: push(std::acos(pop())); break;
        case OpCode::Atan: push(std::atan(pop())); break;
        case OpCode::Sinh: push(std::sinh(pop())); break;
        case OpCode::Cosh: push(std::cosh(pop())); break;
        case OpCode::Tanh: push(std::tanh(pop())); break;
        case OpCode::Asinh: push(std::asinh(pop())); break;
        case OpCode::Acosh: push(std::acosh(pop())); break;
        case OpCode::Atanh: push(std::atanh(pop())); break;
        case OpCode::Sqrt: push(std::sqrt(pop())); break;
        case OpCode::Cbrt: push(std::cbrt(pop())); break;
        case OpCode::Abs: push(std::fabs(pop())); break;
        case OpCode::Exp: push(std::exp(pop())); break;
        case OpCode::Log2: push(std::log2(pop())); break;
        case OpCode::Log10:
        case OpCode::Log: push(std::log10(pop())); break;
        case OpCode::Ln: push(std::log(pop())); break;
        case OpCode::Floor: push(std::floor(pop())); break;
        case OpCode::Ceil: push(std::ceil(pop())); break;
        case OpCode::Round: {
            // JS Math.round rounds half towards +infinity.
            const double v = pop();
            push(std::isnan(v) || std::isinf(v) ? v : std::floor(v + 0.5));
            break;
        }
        case OpCode::Sign: {
            const double v = pop();
            push(std::isnan(v) ? v : (v > 0.0 ? 1.0 : (v < 0.0 ? -1.0 : v)));
            break;
        }
        case OpCode::Sec: push(1.0 / std::cos(pop())); break;
        case OpCode::Csc: push(1.0 / std::sin(pop())); break;
        case OpCode::Cot: push(1.0 / std::tan(pop())); break;
        case OpCode::Min: {
            double best = std::numeric_limits<double>::infinity();
            for (int i = 0; i < ins.argc; ++i) {
                const double v = pop();
                if (std::isnan(v) || std::isnan(best)) best = std::numeric_limits<double>::quiet_NaN();
                else if (v < best) best = v;
            }
            push(best);
            break;
        }
        case OpCode::Max: {
            double best = -std::numeric_limits<double>::infinity();
            for (int i = 0; i < ins.argc; ++i) {
                const double v = pop();
                if (std::isnan(v) || std::isnan(best)) best = std::numeric_limits<double>::quiet_NaN();
                else if (v > best) best = v;
            }
            push(best);
            break;
        }
        case OpCode::PowFn: { const double b = pop(); const double a = pop(); push(std::pow(a, b)); break; }
        case OpCode::Atan2: { const double b = pop(); const double a = pop(); push(std::atan2(a, b)); break; }
        case OpCode::ModFn: { const double b = pop(); const double a = pop(); push(jsMod(a, b)); break; }
        }
    }
    return sp > 0 ? stack[static_cast<size_t>(sp - 1)] : std::numeric_limits<double>::quiet_NaN();
}

bool parseRange(const QString &source, bool &hasRange, double &lo, double &hi, QString &error) {
    if (source.compare(QLatin1String("auto"), Qt::CaseInsensitive) == 0) {
        hasRange = false;
        return true;
    }
    static const QRegularExpression splitRe(R"re(\.\.|,)re");
    const QStringList parts = source.split(splitRe);
    if (parts.size() != 2) {
        error = QStringLiteral("Expected range: a..b");
        return false;
    }
    std::array<double, 2> vals{};
    for (int i = 0; i < 2; ++i) {
        CompiledExpr compiled;
        if (!compileExpression(parts.at(i), compiled, error)) return false;
        if (compiled.usesX) {
            error = QStringLiteral("Range endpoints must be constants");
            return false;
        }
        vals[static_cast<size_t>(i)] = evaluateExpr(compiled, 0.0);
    }
    if (!std::isfinite(vals[0]) || !std::isfinite(vals[1]) || vals[0] >= vals[1] || !std::isfinite(vals[1] - vals[0])) {
        error = QStringLiteral("Expected finite, increasing range endpoints");
        return false;
    }
    hasRange = true;
    lo = vals[0];
    hi = vals[1];
    return true;
}

// D3 d3-array ticks(start, stop, count) algorithm.
double tickIncrement(double start, double stop, int count) {
    const double e10 = std::sqrt(50.0);
    const double e5 = std::sqrt(10.0);
    const double e2 = std::sqrt(2.0);
    const double step = (stop - start) / qMax(0, count);
    const double power = std::floor(std::log10(step));
    const double error = step / std::pow(10.0, power);
    const double factor = error >= e10 ? 10.0 : (error >= e5 ? 5.0 : (error >= e2 ? 2.0 : 1.0));
    if (power < 0.0) {
        double inc = std::pow(10.0, -power) / factor;
        if (!std::isfinite(inc)) return 0.0;
        return -inc;
    }
    return std::pow(10.0, power) * factor;
}

QList<double> d3Ticks(double start, double stop, int count) {
    if (!(count > 0) || !(stop > start)) return {};
    const double step = tickIncrement(start, stop, count);
    if (step == 0.0 || !std::isfinite(step)) return {};
    QList<double> result;
    if (step > 0.0) {
        const auto r0 = static_cast<qint64>(std::round(start / step));
        const auto r1 = static_cast<qint64>(std::round(stop / step));
        qint64 i0 = r0;
        qint64 i1 = r1;
        if (static_cast<double>(i0) * step < start) ++i0;
        if (static_cast<double>(i1) * step > stop) --i1;
        for (qint64 i = i0; i <= i1; ++i) result.append(static_cast<double>(i) * step);
    } else {
        const double inv = -step;
        const auto r0 = static_cast<qint64>(std::round(start * inv));
        const auto r1 = static_cast<qint64>(std::round(stop * inv));
        qint64 i0 = r0;
        qint64 i1 = r1;
        if (static_cast<double>(i0) / inv < start) ++i0;
        if (static_cast<double>(i1) / inv > stop) --i1;
        for (qint64 i = i0; i <= i1; ++i) result.append(static_cast<double>(i) / inv);
    }
    return result;
}

QString formatTick(double value) {
    if (std::fabs(value) < 1e-12) return QStringLiteral("0");
    const double absV = std::fabs(value);
    if (absV - std::floor(absV) > 1e-9) {
        QString s = QString::number(value, 'g', 10);
        return s;
    }
    // Match D3 format("~s") for integer ticks (Unicode minus U+2212).
    const QString sign = value < 0.0 ? QString(QChar(0x2212)) : QString();
    if (absV >= 1e9) return sign + QString::number(absV / 1e9, 'g', 6) + QLatin1Char('G');
    if (absV >= 1e6) return sign + QString::number(absV / 1e6, 'g', 6) + QLatin1Char('M');
    if (absV >= 1e3) return sign + QString::number(absV / 1e3, 'g', 6) + QLatin1Char('k');
    return sign + QString::number(static_cast<qint64>(std::llround(absV)));
}

QFont makeUiFont(int pixelSize, QFont::Weight weight = QFont::Normal) {
    QString family;
    for (const auto *candidate : {"PingFang SC", "Microsoft YaHei UI", "Noto Sans CJK SC", "Source Han Sans SC"}) {
        if (QFontDatabase::hasFamily(QLatin1String(candidate))) {
            family = QLatin1String(candidate);
            break;
        }
    }
    QFont font = family.isEmpty() ? QFontDatabase::systemFont(QFontDatabase::GeneralFont) : QFont(family);
    font.setPixelSize(pixelSize);
    font.setWeight(weight);
    font.setHintingPreference(QFont::PreferNoHinting);
    return font;
}

QFont makeMonoFont(int pixelSize) {
    QFont font(QFontDatabase::hasFamily(QStringLiteral("Liberation Mono"))
               ? QStringLiteral("Liberation Mono")
               : QFontDatabase::systemFont(QFontDatabase::FixedFont).family());
    font.setPixelSize(pixelSize);
    font.setHintingPreference(QFont::PreferNoHinting);
    return font;
}

// Fast separable Gaussian blur on a transparent ARGB32_Premultiplied glow layer.
void gaussianBlur(QImage &img, qreal sigma) {
    if (sigma <= 0.2 || img.isNull()) return;
    const int w = img.width();
    const int h = img.height();
    const int radius = qBound(1, qCeil(sigma * 2.5), 24);
    QList<float> kernel(2 * radius + 1);
    float sum = 0.0F;
    const auto inv2s2 = static_cast<float>(1.0 / (2.0 * sigma * sigma));
    for (int i = -radius; i <= radius; ++i) {
        const float k = std::exp(-static_cast<float>(i * i) * inv2s2);
        kernel[i + radius] = k;
        sum += k;
    }
    for (float &k : kernel) k /= sum;

    QImage temp(w, h, QImage::Format_ARGB32_Premultiplied);
    // Horizontal pass
    for (int y = 0; y < h; ++y) {
        const auto *src = reinterpret_cast<const QRgb *>(img.constScanLine(y));
        auto *dst = reinterpret_cast<QRgb *>(temp.scanLine(y));
        for (int x = 0; x < w; ++x) {
            float a = 0.0F;
            float r = 0.0F;
            float g = 0.0F;
            float b = 0.0F;
            for (int k = -radius; k <= radius; ++k) {
                const int sx = qBound(0, x + k, w - 1);
                const QRgb px = src[sx];
                if (!px) continue;
                const float wt = kernel[k + radius];
                a += static_cast<float>(qAlpha(px)) * wt;
                r += static_cast<float>(qRed(px)) * wt;
                g += static_cast<float>(qGreen(px)) * wt;
                b += static_cast<float>(qBlue(px)) * wt;
            }
            dst[x] = qRgba(qBound(0, qRound(r), 255), qBound(0, qRound(g), 255),
                           qBound(0, qRound(b), 255), qBound(0, qRound(a), 255));
        }
    }
    // Vertical pass
    for (int y = 0; y < h; ++y) {
        auto *dst = reinterpret_cast<QRgb *>(img.scanLine(y));
        for (int x = 0; x < w; ++x) {
            float a = 0.0F;
            float r = 0.0F;
            float g = 0.0F;
            float b = 0.0F;
            for (int k = -radius; k <= radius; ++k) {
                const int sy = qBound(0, y + k, h - 1);
                const QRgb px = reinterpret_cast<const QRgb *>(temp.constScanLine(sy))[x];
                if (!px) continue;
                const float wt = kernel[k + radius];
                a += static_cast<float>(qAlpha(px)) * wt;
                r += static_cast<float>(qRed(px)) * wt;
                g += static_cast<float>(qGreen(px)) * wt;
                b += static_cast<float>(qBlue(px)) * wt;
            }
            dst[x] = qRgba(qBound(0, qRound(r), 255), qBound(0, qRound(g), 255),
                           qBound(0, qRound(b), 255), qBound(0, qRound(a), 255));
        }
    }
}
} // namespace

PlotRenderer::Result PlotRenderer::renderSimplePlot(const QString &source, qreal availableWidth, qreal scale, qreal zoom, bool encodePng) {
    Result out;
    struct Curve {
        CompiledExpr expr;
        QString label;
        QColor color;
    };
    static const std::array<const char *, 8> kPalette = {
        "#22d3ee", "#f471b5", "#a3e635", "#fbbf24", "#a78bfa", "#fb923c", "#60a5fa", "#f87171"
    };

    QString title;
    QString xLabel;
    QString yLabel;
    bool hasXRange = false;
    bool hasYRange = false;
    double xMin = -8.0;
    double xMax = 8.0;
    double yMin = -5.0;
    double yMax = 5.0;
    int plotHeight = 300;
    QList<Curve> curves;

    static const QRegularExpression optionRe(R"re(^(title|x|y|height|xlabel|ylabel)\s*:\s*(.*)$)re",
                                             QRegularExpression::CaseInsensitiveOption);

    const QStringList lines = source.split(QLatin1Char('\n'));
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const QString text = lines.at(i).trimmed();
        if (text.isEmpty() || text.startsWith(QLatin1String("//"))) continue;
        QString lineError;
        const auto opt = optionRe.match(text);
        if (opt.hasMatch()) {
            const QString key = opt.captured(1).toLower();
            const QString value = opt.captured(2).trimmed();
            if (key == QLatin1String("title")) {
                title = value.left(60);
            } else if (key == QLatin1String("xlabel")) {
                xLabel = value.left(60);
            } else if (key == QLatin1String("ylabel")) {
                yLabel = value.left(60);
            } else if (key == QLatin1String("x")) {
                if (!parseRange(value, hasXRange, xMin, xMax, lineError)) {
                    out.error = QStringLiteral("plot: line %1: %2").arg(i + 1).arg(lineError);
                    return out;
                }
            } else if (key == QLatin1String("y")) {
                if (!parseRange(value, hasYRange, yMin, yMax, lineError)) {
                    out.error = QStringLiteral("plot: line %1: %2").arg(i + 1).arg(lineError);
                    return out;
                }
            } else if (key == QLatin1String("height")) {
                bool ok = false;
                const double h = value.toDouble(&ok);
                if (!ok || !std::isfinite(h) || h <= 0.0) {
                    out.error = QStringLiteral("plot: line %1: Invalid height").arg(i + 1);
                    return out;
                }
                plotHeight = qBound(200, static_cast<int>(std::floor(h + 0.5)), 560);
            }
            continue;
        }
        const qsizetype hash = text.indexOf(QLatin1Char('#'));
        const QString expression = (hash < 0 ? text : text.left(hash)).trimmed();
        if (expression.isEmpty()) continue;
        if (curves.size() == 8) {
            out.error = QStringLiteral("plot: line %1: At most 8 curves are supported").arg(i + 1);
            return out;
        }
        CompiledExpr compiled;
        if (!compileExpression(expression, compiled, lineError)) {
            out.error = QStringLiteral("plot: line %1: %2").arg(i + 1).arg(lineError);
            return out;
        }
        QString label = hash < 0 ? expression : text.mid(hash + 1).trimmed();
        if (label.isEmpty()) label = expression;
        curves.append({std::move(compiled), label, QColor(QLatin1String(kPalette[static_cast<size_t>(curves.size())]))});
    }

    if (curves.isEmpty()) {
        out.error = QStringLiteral("plot: expected at least one function");
        return out;
    }
    if (!hasXRange) {
        xMin = -8.0;
        xMax = 8.0;
    }
    if (!hasYRange) {
        QList<double> values;
        values.reserve(curves.size() * 241);
        for (const auto &curve : curves) {
            for (int s = 0; s <= 240; ++s) {
                const double x = xMin + (xMax - xMin) * static_cast<double>(s) / 240.0;
                const double y = evaluateExpr(curve.expr, x);
                if (std::isfinite(y)) values.append(y);
            }
        }
        std::sort(values.begin(), values.end());
        double low = values.isEmpty() ? -5.0 : values.at(static_cast<qsizetype>(std::floor(0.04 * static_cast<double>(values.size() - 1))));
        double high = values.isEmpty() ? 5.0 : values.at(static_cast<qsizetype>(std::floor(0.96 * static_cast<double>(values.size() - 1))));
        if (high - low < 1e-9) {
            low -= 1.0;
            high += 1.0;
        }
        const double span = high - low;
        if (low > 0.0 && low < span * 0.7) low = 0.0;
        if (high < 0.0 && -high < span * 0.7) high = 0.0;
        const double pad = (high - low) * 0.14;
        yMin = low - pad;
        yMax = high + pad;
        if (!std::isfinite(yMin) || !std::isfinite(yMax) || !(yMax > yMin) || !std::isfinite(yMax - yMin)) {
            out.error = QStringLiteral("plot: cannot determine y range; specify y: a..b");
            return out;
        }
    }

    const qreal width = qMax<qreal>(1.0, (std::isfinite(availableWidth) && availableWidth > 0.0) ? availableWidth : 800.0);
    const qreal mLeft = 40.0;
    const qreal mRight = 20.0;
    const qreal mTop = title.isEmpty() ? 20.0 : 40.0;
    const qreal mBottom = 20.0;
    const qreal innerW = qMax<qreal>(1.0, width - mLeft - mRight);
    const qreal innerH = qMax<qreal>(1.0, static_cast<qreal>(plotHeight) - mTop - mBottom);

    // Pre-compute legend chip layout to determine total SVG height (exact match to plot.js).
    const QFont chipFont = makeMonoFont(11);
    const QFontMetricsF chipMetrics(chipFont);
    struct ChipLayout {
        qreal x = 0.0;
        qreal y = 0.0;
        qreal w = 0.0;
        qreal textW = 0.0;
    };
    QList<ChipLayout> chips;
    chips.reserve(curves.size());
    qreal chipX = 16.0;
    qreal chipY = static_cast<qreal>(plotHeight) + 34.0;
    for (const auto &curve : curves) {
        const qreal tw = chipMetrics.horizontalAdvance(curve.label);
        const qreal cw = qMin(width - 32.0, tw + 34.0);
        if (chipX > 16.0 && chipX + cw > width - 16.0) {
            chipX = 16.0;
            chipY += 32.0;
        }
        chips.append({chipX, chipY, cw, tw});
        chipX += cw + 8.0;
    }
    const qreal totalHeight = chipY + 38.0;

    const QSize logical(qMax(1, qCeil(width * zoom)), qMax(1, qCeil(totalHeight * zoom)));
    const QSize pixels(qMax(1, qCeil(static_cast<qreal>(logical.width()) * scale)),
                       qMax(1, qCeil(static_cast<qreal>(logical.height()) * scale)));
    QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);

    const qreal sx = static_cast<qreal>(pixels.width()) / width;
    const qreal sy = static_cast<qreal>(pixels.height()) / totalHeight;

    QPainter painter(&image);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
    painter.scale(sx, sy);

    // Background gradient & rounded border.
    QLinearGradient bgGrad(0.0, 0.0, 0.0, totalHeight);
    bgGrad.setColorAt(0.0, QColor(QStringLiteral("#0d1430")));
    bgGrad.setColorAt(1.0, QColor(QStringLiteral("#080d1f")));
    painter.setPen(QPen(QColor(QStringLiteral("#233158")), 1.0));
    painter.setBrush(bgGrad);
    painter.drawRoundedRect(QRectF(0.5, 0.5, width - 1.0, totalHeight - 1.0), 14.0, 14.0);

    auto mapX = [&](double x) { return mLeft + (x - xMin) / (xMax - xMin) * innerW; };
    auto mapY = [&](double y) { return mTop + (yMax - y) / (yMax - yMin) * innerH; };

    // Grid lines & axes box.
    const QList<double> xTicks = d3Ticks(xMin, xMax, 10);
    const QList<double> yTicks = d3Ticks(yMin, yMax, 10);
    QColor gridColor(QStringLiteral("#7896f0"));
    gridColor.setAlphaF(0.24F);
    painter.setPen(QPen(gridColor, 1.0));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(QRectF(mLeft, mTop, innerW, innerH));
    QPen dashGridPen(gridColor, 0.9, Qt::DashLine, Qt::RoundCap);
    dashGridPen.setDashPattern({3.5, 3.5});
    painter.setPen(dashGridPen);
    for (double tx : xTicks) {
        const qreal px = mapX(tx);
        if (px > mLeft + 0.5 && px < mLeft + innerW - 0.5) painter.drawLine(QPointF(px, mTop), QPointF(px, mTop + innerH));
    }
    for (double ty : yTicks) {
        const qreal py = mapY(ty);
        if (py > mTop + 0.5 && py < mTop + innerH - 0.5) painter.drawLine(QPointF(mLeft, py), QPointF(mLeft + innerW, py));
    }

    // Origin axes (x = 0, y = 0).
    QColor originColor(QStringLiteral("#8fa3e8"));
    originColor.setAlphaF(0.68F);
    painter.setPen(QPen(originColor, 1.2));
    if (xMin <= 0.0 && xMax >= 0.0) {
        const qreal ox = mapX(0.0);
        painter.drawLine(QPointF(ox, mTop), QPointF(ox, mTop + innerH));
    }
    if (yMin <= 0.0 && yMax >= 0.0) {
        const qreal oy = mapY(0.0);
        painter.drawLine(QPointF(mLeft, oy), QPointF(mLeft + innerW, oy));
    }

    // Short tick marks & tick labels.
    const QFont tickFont = makeUiFont(11);
    const QFontMetricsF tickMetrics(tickFont);
    painter.setFont(tickFont);
    for (double tx : xTicks) {
        const QString label = formatTick(tx);
        const qreal px = mapX(tx);
        const qreal tw = tickMetrics.horizontalAdvance(label);
        painter.setPen(QPen(originColor, 1.0));
        painter.drawLine(QPointF(px, mTop + innerH), QPointF(px, mTop + innerH + 3.5));
        painter.setPen(QColor(QStringLiteral("#ccd6f6")));
        painter.drawText(QPointF(px - tw / 2.0, mTop + innerH + 14.0), label);
    }
    for (double ty : yTicks) {
        const QString label = formatTick(ty);
        const qreal py = mapY(ty);
        const qreal tw = tickMetrics.horizontalAdvance(label);
        painter.setPen(QPen(originColor, 1.0));
        painter.drawLine(QPointF(mLeft - 3.5, py), QPointF(mLeft, py));
        painter.setPen(QColor(QStringLiteral("#ccd6f6")));
        painter.drawText(QPointF(mLeft - 7.0 - tw, py + (tickMetrics.ascent() - tickMetrics.descent()) / 2.0), label);
    }

    // Sample curves into QPainterPaths (matching simple-plot.js asymptote breaking).
    const int sampleCount = qBound(64, static_cast<int>(std::floor(innerW * 2.0 + 0.5)), 4000);
    QList<QPainterPath> paths;
    paths.reserve(curves.size());
    for (const auto &curve : curves) {
        QPainterPath path;
        bool hasPrev = false;
        double prevY = 0.0;
        double prevPixel = 0.0;
        for (int s = 0; s <= sampleCount; ++s) {
            const double x = xMin + (xMax - xMin) * static_cast<double>(s) / static_cast<double>(sampleCount);
            const double y = evaluateExpr(curve.expr, x);
            if (!std::isfinite(y)) {
                hasPrev = false;
                continue;
            }
            const double localPx = (yMax - y) / (yMax - yMin) * innerH;
            const double jump = hasPrev ? std::fabs(localPx - prevPixel) : 0.0;
            const bool split = !hasPrev
                || jump > innerH * 8.0
                || (jump > innerH * 3.0 && prevY * y < 0.0
                    && qMax(std::fabs(y), std::fabs(prevY)) > (yMax - yMin) * 2.0);
            const double clampedY = qBound(-innerH * 4.0, localPx, innerH * 5.0);
            const QPointF pt(mLeft + (x - xMin) / (xMax - xMin) * innerW, mTop + clampedY);
            if (split) path.moveTo(pt);
            else path.lineTo(pt);
            prevY = y;
            prevPixel = localPx;
            hasPrev = true;
        }
        paths.append(std::move(path));
    }

    // Draw curve glow on a half-res offscreen buffer with Gaussian blur (stdDeviation=4 user units).
    const qreal glowScale = qMax<qreal>(0.5, sx * 0.5);
    const int glowW = qMax(1, qCeil(innerW * glowScale));
    const int glowH = qMax(1, qCeil(innerH * glowScale));
    QImage glowImg(glowW, glowH, QImage::Format_ARGB32_Premultiplied);
    glowImg.fill(Qt::transparent);
    {
        QPainter gp(&glowImg);
        gp.setRenderHint(QPainter::Antialiasing, true);
        gp.scale(static_cast<qreal>(glowW) / innerW, static_cast<qreal>(glowH) / innerH);
        gp.translate(-mLeft, -mTop);
        for (qsizetype i = 0; i < curves.size(); ++i) {
            gp.setPen(QPen(curves.at(i).color, 2.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            gp.drawPath(paths.at(i));
        }
    }
    gaussianBlur(glowImg, 4.0 * (static_cast<qreal>(glowW) / innerW));

    painter.save();
    painter.setClipRect(QRectF(mLeft, mTop, innerW, innerH));
    painter.drawImage(QRectF(mLeft, mTop, innerW, innerH), glowImg);
    for (qsizetype i = 0; i < curves.size(); ++i) {
        painter.setPen(QPen(curves.at(i).color, 2.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(paths.at(i));
    }
    painter.restore();

    // Title.
    if (!title.isEmpty()) {
        const QFont titleFont = makeUiFont(16, QFont::Bold);
        const QFontMetricsF tm(titleFont);
        painter.setFont(titleFont);
        painter.setPen(QColor(QStringLiteral("#e9edff")));
        const qreal tw = tm.horizontalAdvance(title);
        painter.drawText(QPointF(mLeft + (innerW - tw) / 2.0, mTop / 2.0 + (tm.ascent() - tm.descent()) / 2.0), title);
    }

    // Axis labels (x centered below plot, y rotated -90 on left).
    const QFont axisFont = makeUiFont(13);
    const QFontMetricsF am(axisFont);
    painter.setFont(axisFont);
    painter.setPen(QColor(QStringLiteral("#ccd6f6")));
    const QString xText = xLabel.isEmpty() ? QStringLiteral("x") : xLabel;
    const QString yText = yLabel.isEmpty() ? QStringLiteral("y") : yLabel;
    painter.drawText(QPointF((width - am.horizontalAdvance(xText)) / 2.0, static_cast<qreal>(plotHeight) + 18.0), xText);
    painter.save();
    painter.translate(14.0, static_cast<qreal>(plotHeight) / 2.0);
    painter.rotate(-90.0);
    painter.drawText(QPointF(-am.horizontalAdvance(yText) / 2.0, 0.0), yText);
    painter.restore();

    // Legend chips.
    painter.setFont(chipFont);
    for (qsizetype i = 0; i < curves.size(); ++i) {
        const auto &chip = chips.at(i);
        const QColor color = curves.at(i).color;
        QColor fill = color;
        fill.setAlphaF(0.08F);
        QColor stroke = color;
        stroke.setAlphaF(0.40F);
        painter.setBrush(fill);
        painter.setPen(QPen(stroke, 1.0));
        painter.drawRoundedRect(QRectF(chip.x, chip.y, chip.w, 24.0), 12.0, 12.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawEllipse(QPointF(chip.x + 12.0, chip.y + 12.0), 3.5, 3.5);
        painter.setPen(QColor(QStringLiteral("#e9edff")));
        const qreal maxTextW = qMax<qreal>(1.0, chip.w - 34.0);
        if (chip.textW > maxTextW) {
            painter.save();
            painter.translate(chip.x + 23.0, chip.y + 16.0);
            painter.scale(maxTextW / chip.textW, 1.0);
            painter.drawText(QPointF(0.0, 0.0), curves.at(i).label);
            painter.restore();
        } else {
            painter.drawText(QPointF(chip.x + 23.0, chip.y + 16.0), curves.at(i).label);
        }
    }
    painter.end();

    if (encodePng) {
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        if (!image.save(&buffer, "PNG")) {
            out.error = QStringLiteral("Failed to encode plot PNG");
            return out;
        }
        out.png = png;
    }
    out.image = image;
    out.logicalSize = logical;
    out.naturalSize = QSizeF(width, totalHeight);
    return out;
}
