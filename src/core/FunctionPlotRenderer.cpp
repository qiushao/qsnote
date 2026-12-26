#include "FunctionPlotRenderer.h"
#include <QBuffer>
#include <QColor>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QHash>
#include <QList>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QVariant>
#include <QtMath>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kE = 2.71828182845904523536;
constexpr double kTwoPi = 2.0 * kPi;
constexpr double kHalfPi = 0.5 * kPi;
constexpr double kJsMaxSafeInt = 9007199254740991.0;

constexpr std::array<const char *, 9> kColors = {
    "#6366f1", "#ef4444", "#10b981", "#f59e0b", "#0ea5e9", "#8b5cf6", "#ec4899", "#14b8a6", "#f97316"
};

bool isJson5Whitespace(QChar ch) {
    const auto u = ch.unicode();
    return u == ' ' || u == '\t' || u == '\r' || u == '\n' || u == '\v' || u == '\f'
        || u == 0x00A0 || u == 0xFEFF || u == 0x2028 || u == 0x2029 || ch.category() == QChar::Separator_Space;
}

bool isLineTerminator(QChar ch) {
    const auto u = ch.unicode();
    return u == '\n' || u == '\r' || u == 0x2028 || u == 0x2029;
}

bool isIdentStart(QChar ch) {
    return ch == QLatin1Char('_') || ch == QLatin1Char('$') || ch.isLetter();
}

bool isIdentPart(QChar ch) {
    return isIdentStart(ch) || ch.isDigit() || ch.unicode() == 0x200C || ch.unicode() == 0x200D;
}

int hexDigit(QChar ch) {
    const auto u = ch.unicode();
    if (u >= '0' && u <= '9') return u - '0';
    if (u >= 'a' && u <= 'f') return 10 + (u - 'a');
    if (u >= 'A' && u <= 'F') return 10 + (u - 'A');
    return -1;
}

class Json5Parser {
public:
    explicit Json5Parser(QString input) : text_(std::move(input)) {}

    bool parse(QVariant &out, QString &error) {
        enum class FrameKind { Object, Array };
        enum class State {
            Value,
            ObjKeyOrEnd,
            ObjAfterKey,
            ObjAfterVal,
            ArrValOrEnd,
            ArrAfterVal,
            Done
        };
        struct Frame {
            FrameKind kind;
            QVariantMap obj;
            QVariantList arr;
            QString pendingKey;
        };

        QList<Frame> stack;
        State state = State::Value;
        QVariant root;
        bool hasRoot = false;

        auto assignValue = [&](QVariant val) -> bool {
            if (stack.isEmpty()) {
                root = std::move(val);
                hasRoot = true;
                state = State::Done;
                return true;
            }
            auto &top = stack.last();
            if (top.kind == FrameKind::Object) {
                top.obj.insert(top.pendingKey, val);
                top.pendingKey.clear();
                state = State::ObjAfterVal;
            } else {
                top.arr.append(std::move(val));
                state = State::ArrAfterVal;
            }
            return true;
        };

        while (true) {
            if (!skipWsAndComments(error)) return false;

            if (state == State::Done) {
                if (pos_ < text_.size()) {
                    error = syntaxError(QStringLiteral("invalid character '%1'").arg(text_.at(pos_)));
                    return false;
                }
                if (!hasRoot) {
                    error = syntaxError(QStringLiteral("invalid end of input"));
                    return false;
                }
                out = std::move(root);
                return true;
            }

            if (pos_ >= text_.size()) {
                error = syntaxError(QStringLiteral("invalid end of input"));
                return false;
            }

            const QChar ch = text_.at(pos_);
            if (state == State::ObjKeyOrEnd) {
                if (ch == QLatin1Char('}')) {
                    advance();
                    QVariantMap done = std::move(stack.last().obj);
                    stack.removeLast();
                    assignValue(QVariant::fromValue(done));
                    continue;
                }
                QString key;
                if (ch == QLatin1Char('"') || ch == QLatin1Char('\'')) {
                    if (!parseString(key, error)) return false;
                } else {
                    if (!parseIdentifier(key, error)) return false;
                }
                stack.last().pendingKey = std::move(key);
                state = State::ObjAfterKey;
                continue;
            }

            if (state == State::ObjAfterKey) {
                if (ch != QLatin1Char(':')) {
                    error = syntaxError(QStringLiteral("invalid character '%1'").arg(ch));
                    return false;
                }
                advance();
                state = State::Value;
                continue;
            }

            if (state == State::ObjAfterVal) {
                if (ch == QLatin1Char(',')) {
                    advance();
                    state = State::ObjKeyOrEnd;
                    continue;
                }
                if (ch == QLatin1Char('}')) {
                    advance();
                    QVariantMap done = std::move(stack.last().obj);
                    stack.removeLast();
                    assignValue(QVariant::fromValue(done));
                    continue;
                }
                error = syntaxError(QStringLiteral("invalid character '%1'").arg(ch));
                return false;
            }

            if (state == State::ArrValOrEnd) {
                if (ch == QLatin1Char(']')) {
                    advance();
                    QVariantList done = std::move(stack.last().arr);
                    stack.removeLast();
                    assignValue(QVariant::fromValue(done));
                    continue;
                }
                state = State::Value;
                continue;
            }

            if (state == State::ArrAfterVal) {
                if (ch == QLatin1Char(',')) {
                    advance();
                    state = State::ArrValOrEnd;
                    continue;
                }
                if (ch == QLatin1Char(']')) {
                    advance();
                    QVariantList done = std::move(stack.last().arr);
                    stack.removeLast();
                    assignValue(QVariant::fromValue(done));
                    continue;
                }
                error = syntaxError(QStringLiteral("invalid character '%1'").arg(ch));
                return false;
            }

            // State::Value
            if (ch == QLatin1Char('{')) {
                if (stack.size() >= 64) {
                    error = syntaxError(QStringLiteral("nesting depth exceeded"));
                    return false;
                }
                advance();
                stack.append({FrameKind::Object, {}, {}, {}});
                state = State::ObjKeyOrEnd;
                continue;
            }
            if (ch == QLatin1Char('[')) {
                if (stack.size() >= 64) {
                    error = syntaxError(QStringLiteral("nesting depth exceeded"));
                    return false;
                }
                advance();
                stack.append({FrameKind::Array, {}, {}, {}});
                state = State::ArrValOrEnd;
                continue;
            }
            if (ch == QLatin1Char('"') || ch == QLatin1Char('\'')) {
                QString str;
                if (!parseString(str, error)) return false;
                assignValue(str);
                continue;
            }
            if (ch == QLatin1Char('+') || ch == QLatin1Char('-') || ch == QLatin1Char('.')
                || (ch >= QLatin1Char('0') && ch <= QLatin1Char('9'))) {
                double num = 0.0;
                if (!parseNumber(num, error)) return false;
                assignValue(num);
                continue;
            }
            if (matchKeyword(QStringLiteral("true"))) {
                assignValue(true);
                continue;
            }
            if (matchKeyword(QStringLiteral("false"))) {
                assignValue(false);
                continue;
            }
            if (matchKeyword(QStringLiteral("null"))) {
                assignValue(QVariant());
                continue;
            }
            if (matchKeyword(QStringLiteral("Infinity"))) {
                assignValue(std::numeric_limits<double>::infinity());
                continue;
            }
            if (matchKeyword(QStringLiteral("NaN"))) {
                assignValue(std::numeric_limits<double>::quiet_NaN());
                continue;
            }
            error = syntaxError(QStringLiteral("invalid character '%1'").arg(ch));
            return false;
        }
    }

private:
    void advance() {
        if (pos_ >= text_.size()) return;
        const QChar ch = text_.at(pos_++);
        if (ch == QLatin1Char('\r')) {
            if (pos_ < text_.size() && text_.at(pos_) == QLatin1Char('\n')) ++pos_;
            ++line_;
            col_ = 1;
        } else if (isLineTerminator(ch)) {
            ++line_;
            col_ = 1;
        } else {
            ++col_;
        }
    }

    [[nodiscard]] QString syntaxError(const QString &detail) const {
        return QStringLiteral("JSON5: %1 at %2:%3").arg(detail).arg(line_).arg(col_);
    }

    bool skipWsAndComments(QString &error) {
        while (pos_ < text_.size()) {
            const QChar ch = text_.at(pos_);
            if (isJson5Whitespace(ch)) {
                advance();
                continue;
            }
            if (ch == QLatin1Char('/') && pos_ + 1 < text_.size()) {
                const QChar next = text_.at(pos_ + 1);
                if (next == QLatin1Char('/')) {
                    advance();
                    advance();
                    while (pos_ < text_.size() && !isLineTerminator(text_.at(pos_))) advance();
                    continue;
                }
                if (next == QLatin1Char('*')) {
                    advance();
                    advance();
                    bool closed = false;
                    while (pos_ + 1 < text_.size()) {
                        if (text_.at(pos_) == QLatin1Char('*') && text_.at(pos_ + 1) == QLatin1Char('/')) {
                            advance();
                            advance();
                            closed = true;
                            break;
                        }
                        advance();
                    }
                    if (!closed) {
                        error = syntaxError(QStringLiteral("invalid end of input"));
                        return false;
                    }
                    continue;
                }
            }
            break;
        }
        return true;
    }

    bool matchKeyword(const QString &kw) {
        if (!text_.mid(pos_, kw.size()).startsWith(kw)) return false;
        if (pos_ + kw.size() < text_.size() && isIdentPart(text_.at(pos_ + kw.size()))) return false;
        for (qsizetype i = 0; i < kw.size(); ++i) advance();
        return true;
    }

    bool parseHexEscape(int count, QChar &out, QString &error) {
        int code = 0;
        for (int i = 0; i < count; ++i) {
            if (pos_ >= text_.size()) {
                error = syntaxError(QStringLiteral("invalid end of input"));
                return false;
            }
            const int d = hexDigit(text_.at(pos_));
            if (d < 0) {
                error = syntaxError(QStringLiteral("invalid character '%1'").arg(text_.at(pos_)));
                return false;
            }
            code = (code << 4) | d;
            advance();
        }
        out = QChar(static_cast<ushort>(code));
        return true;
    }

    bool parseIdentifier(QString &out, QString &error) {
        out.clear();
        bool first = true;
        while (pos_ < text_.size()) {
            const QChar ch = text_.at(pos_);
            if (ch == QLatin1Char('\\') && pos_ + 1 < text_.size() && text_.at(pos_ + 1) == QLatin1Char('u')) {
                advance();
                advance();
                QChar decoded;
                if (!parseHexEscape(4, decoded, error)) return false;
                if (first ? !isIdentStart(decoded) : !isIdentPart(decoded)) {
                    error = syntaxError(QStringLiteral("invalid identifier character"));
                    return false;
                }
                out.append(decoded);
                first = false;
                continue;
            }
            if (first ? isIdentStart(ch) : isIdentPart(ch)) {
                out.append(ch);
                advance();
                first = false;
                continue;
            }
            break;
        }
        if (out.isEmpty()) {
            error = syntaxError(QStringLiteral("invalid character '%1'").arg(text_.at(pos_)));
            return false;
        }
        return true;
    }

    bool parseString(QString &out, QString &error) {
        const QChar quote = text_.at(pos_);
        advance();
        out.clear();
        while (pos_ < text_.size()) {
            const QChar ch = text_.at(pos_);
            if (ch == quote) {
                advance();
                return true;
            }
            if (ch == QLatin1Char('\\')) {
                advance();
                if (pos_ >= text_.size()) {
                    error = syntaxError(QStringLiteral("invalid end of input"));
                    return false;
                }
                const QChar esc = text_.at(pos_);
                if (isLineTerminator(esc)) {
                    advance();
                    continue;
                }
                advance();
                switch (esc.unicode()) {
                case '\'': out.append(QLatin1Char('\'')); break;
                case '"': out.append(QLatin1Char('"')); break;
                case '\\': out.append(QLatin1Char('\\')); break;
                case 'b': out.append(QLatin1Char('\b')); break;
                case 'f': out.append(QLatin1Char('\f')); break;
                case 'n': out.append(QLatin1Char('\n')); break;
                case 'r': out.append(QLatin1Char('\r')); break;
                case 't': out.append(QLatin1Char('\t')); break;
                case 'v': out.append(QLatin1Char('\v')); break;
                case '0':
                    if (pos_ < text_.size() && text_.at(pos_).isDigit()) {
                        error = syntaxError(QStringLiteral("invalid octal escape"));
                        return false;
                    }
                    out.append(QChar(0));
                    break;
                case 'x': {
                    QChar c;
                    if (!parseHexEscape(2, c, error)) return false;
                    out.append(c);
                    break;
                }
                case 'u': {
                    QChar c;
                    if (!parseHexEscape(4, c, error)) return false;
                    out.append(c);
                    break;
                }
                default:
                    if (esc >= QLatin1Char('1') && esc <= QLatin1Char('9')) {
                        error = syntaxError(QStringLiteral("invalid escape"));
                        return false;
                    }
                    out.append(esc);
                    break;
                }
                continue;
            }
            if (ch == QLatin1Char('\n') || ch == QLatin1Char('\r')) {
                error = syntaxError(QStringLiteral("invalid character in string"));
                return false;
            }
            out.append(ch);
            advance();
        }
        error = syntaxError(QStringLiteral("invalid end of input"));
        return false;
    }

    bool parseNumber(double &out, QString &error) {
        double sign = 1.0;
        if (text_.at(pos_) == QLatin1Char('+')) {
            advance();
        } else if (text_.at(pos_) == QLatin1Char('-')) {
            sign = -1.0;
            advance();
        }
        if (pos_ >= text_.size()) {
            error = syntaxError(QStringLiteral("invalid end of input"));
            return false;
        }
        if (matchKeyword(QStringLiteral("Infinity"))) {
            out = sign * std::numeric_limits<double>::infinity();
            return true;
        }
        if (matchKeyword(QStringLiteral("NaN"))) {
            out = std::numeric_limits<double>::quiet_NaN();
            return true;
        }
        if (text_.at(pos_) == QLatin1Char('0') && pos_ + 1 < text_.size()
            && (text_.at(pos_ + 1) == QLatin1Char('x') || text_.at(pos_ + 1) == QLatin1Char('X'))) {
            advance();
            advance();
            double value = 0.0;
            int digits = 0;
            while (pos_ < text_.size()) {
                const int d = hexDigit(text_.at(pos_));
                if (d < 0) break;
                value = value * 16.0 + static_cast<double>(d);
                ++digits;
                advance();
            }
            if (digits == 0) {
                error = syntaxError(QStringLiteral("invalid hex number"));
                return false;
            }
            out = sign * value;
            return true;
        }
        const qsizetype start = pos_;
        bool hasInt = false;
        bool hasFrac = false;
        while (pos_ < text_.size() && text_.at(pos_) >= QLatin1Char('0') && text_.at(pos_) <= QLatin1Char('9')) {
            hasInt = true;
            advance();
        }
        if (pos_ < text_.size() && text_.at(pos_) == QLatin1Char('.')) {
            advance();
            while (pos_ < text_.size() && text_.at(pos_) >= QLatin1Char('0') && text_.at(pos_) <= QLatin1Char('9')) {
                hasFrac = true;
                advance();
            }
        }
        if (!hasInt && !hasFrac) {
            error = syntaxError(QStringLiteral("invalid character '%1'").arg(text_.at(pos_)));
            return false;
        }
        if (pos_ < text_.size() && (text_.at(pos_) == QLatin1Char('e') || text_.at(pos_) == QLatin1Char('E'))) {
            advance();
            if (pos_ < text_.size() && (text_.at(pos_) == QLatin1Char('+') || text_.at(pos_) == QLatin1Char('-'))) advance();
            bool hasExp = false;
            while (pos_ < text_.size() && text_.at(pos_) >= QLatin1Char('0') && text_.at(pos_) <= QLatin1Char('9')) {
                hasExp = true;
                advance();
            }
            if (!hasExp) {
                error = syntaxError(QStringLiteral("invalid exponent"));
                return false;
            }
        }
        bool ok = false;
        const double val = text_.mid(start, pos_ - start).toDouble(&ok);
        if (!ok) {
            error = syntaxError(QStringLiteral("invalid number"));
            return false;
        }
        out = sign * val;
        return true;
    }

    QString text_;
    qsizetype pos_ = 0;
    int line_ = 1;
    int col_ = 1;
};

bool isVariantNumber(const QVariant &v) {
    const auto id = v.typeId();
    return id == QMetaType::Double || id == QMetaType::Float || id == QMetaType::Int || id == QMetaType::LongLong;
}

// ---------- Math expression compiler (iterative Pratt -> RPN) ----------

enum class OpCode {
    PushConst, PushVar, Neg, Fact,
    Add, Sub, Mul, Div, Mod, Pow,
    Sin, Cos, Tan, Asin, Acos, Atan, Sinh, Cosh, Tanh,
    Asinh, Acosh, Atanh, Sqrt, Cbrt, Abs, Exp, Log, Log2, Log10,
    Floor, Ceil, Round, Sign, NthRoot, Factorial,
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
    QString varName;
    int argc = 0;
};

struct CompiledExpr {
    QList<Instr> code;
};

const QHash<QString, FuncSpec> &mathFunctions() {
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
        {QStringLiteral("log"), {OpCode::Log, 1, 1}},
        {QStringLiteral("ln"), {OpCode::Log, 1, 1}},
        {QStringLiteral("log2"), {OpCode::Log2, 1, 1}},
        {QStringLiteral("log10"), {OpCode::Log10, 1, 1}},
        {QStringLiteral("floor"), {OpCode::Floor, 1, 1}},
        {QStringLiteral("ceil"), {OpCode::Ceil, 1, 1}},
        {QStringLiteral("round"), {OpCode::Round, 1, 1}},
        {QStringLiteral("sign"), {OpCode::Sign, 1, 1}},
        {QStringLiteral("nthroot"), {OpCode::NthRoot, 2, 2}},
        {QStringLiteral("factorial"), {OpCode::Factorial, 1, 1}},
        {QStringLiteral("min"), {OpCode::Min, 2, 8}},
        {QStringLiteral("max"), {OpCode::Max, 2, 8}},
        {QStringLiteral("pow"), {OpCode::PowFn, 2, 2}},
        {QStringLiteral("atan2"), {OpCode::Atan2, 2, 2}},
        {QStringLiteral("mod"), {OpCode::ModFn, 2, 2}},
    };
    return table;
}

bool lookupConstant(const QString &name, double &value) {
    const QString low = name.toLower();
    if (low == QLatin1String("pi")) { value = kPi; return true; }
    if (low == QLatin1String("e")) { value = kE; return true; }
    if (name == QLatin1String("LN2")) { value = std::log(2.0); return true; }
    if (name == QLatin1String("LN10")) { value = std::log(10.0); return true; }
    if (name == QLatin1String("LOG2E")) { value = 1.0 / std::log(2.0); return true; }
    if (name == QLatin1String("LOG10E")) { value = 1.0 / std::log(10.0); return true; }
    if (name == QLatin1String("SQRT1_2")) { value = std::sqrt(0.5); return true; }
    if (name == QLatin1String("SQRT2")) { value = std::sqrt(2.0); return true; }
    return false;
}

struct ExprToken {
    enum class Kind { Number, Ident, Op, LParen, RParen, Comma, Bang };
    Kind kind = Kind::Op;
    QString text;
    double number = 0.0;
};

bool tokenizeExpr(const QString &source, QList<ExprToken> &tokens, QString &error) {
    tokens.clear();
    qsizetype i = 0;
    const qsizetype n = source.size();
    while (i < n) {
        const QChar ch = source.at(i);
        if (ch.isSpace()) { ++i; continue; }
        if ((ch >= QLatin1Char('0') && ch <= QLatin1Char('9'))
            || (ch == QLatin1Char('.') && i + 1 < n && source.at(i + 1) >= QLatin1Char('0') && source.at(i + 1) <= QLatin1Char('9'))) {
            const qsizetype start = i;
            while (i < n && source.at(i) >= QLatin1Char('0') && source.at(i) <= QLatin1Char('9')) ++i;
            if (i < n && source.at(i) == QLatin1Char('.')) {
                ++i;
                while (i < n && source.at(i) >= QLatin1Char('0') && source.at(i) <= QLatin1Char('9')) ++i;
            }
            if (i < n && (source.at(i) == QLatin1Char('e') || source.at(i) == QLatin1Char('E'))) {
                const qsizetype expPos = i++;
                if (i < n && (source.at(i) == QLatin1Char('+') || source.at(i) == QLatin1Char('-'))) ++i;
                if (i < n && source.at(i) >= QLatin1Char('0') && source.at(i) <= QLatin1Char('9')) {
                    while (i < n && source.at(i) >= QLatin1Char('0') && source.at(i) <= QLatin1Char('9')) ++i;
                } else {
                    i = expPos;
                }
            }
            const QString numStr = source.mid(start, i - start);
            bool ok = false;
            const double val = numStr.toDouble(&ok);
            if (!ok) { error = QStringLiteral("invalid number: %1").arg(numStr); return false; }
            tokens.append({ExprToken::Kind::Number, numStr, val});
            continue;
        }
        if ((ch >= QLatin1Char('a') && ch <= QLatin1Char('z'))
            || (ch >= QLatin1Char('A') && ch <= QLatin1Char('Z'))
            || ch == QLatin1Char('_')) {
            const qsizetype start = i++;
            while (i < n && (source.at(i).isLetterOrNumber() || source.at(i) == QLatin1Char('_'))) ++i;
            tokens.append({ExprToken::Kind::Ident, source.mid(start, i - start), 0.0});
            continue;
        }
        if (ch == QLatin1Char('*') && i + 1 < n && source.at(i + 1) == QLatin1Char('*')) {
            tokens.append({ExprToken::Kind::Op, QStringLiteral("^"), 0.0});
            i += 2;
            continue;
        }
        if (ch == QLatin1Char('+') || ch == QLatin1Char('-') || ch == QLatin1Char('*')
            || ch == QLatin1Char('/') || ch == QLatin1Char('%') || ch == QLatin1Char('^')) {
            tokens.append({ExprToken::Kind::Op, QString(ch), 0.0});
            ++i;
            continue;
        }
        if (ch == QLatin1Char('(')) { tokens.append({ExprToken::Kind::LParen, QString(ch), 0.0}); ++i; continue; }
        if (ch == QLatin1Char(')')) { tokens.append({ExprToken::Kind::RParen, QString(ch), 0.0}); ++i; continue; }
        if (ch == QLatin1Char(',')) { tokens.append({ExprToken::Kind::Comma, QString(ch), 0.0}); ++i; continue; }
        if (ch == QLatin1Char('!')) { tokens.append({ExprToken::Kind::Bang, QString(ch), 0.0}); ++i; continue; }
        error = QStringLiteral("unexpected character '%1'").arg(ch);
        return false;
    }
    if (tokens.size() > 800) {
        error = QStringLiteral("expression is too complex");
        return false;
    }
    return true;
}

int opPrecedence(const QString &op, OpCode &code) {
    if (op == QLatin1String("+")) { code = OpCode::Add; return 10; }
    if (op == QLatin1String("-")) { code = OpCode::Sub; return 10; }
    if (op == QLatin1String("*")) { code = OpCode::Mul; return 20; }
    if (op == QLatin1String("/")) { code = OpCode::Div; return 20; }
    if (op == QLatin1String("%")) { code = OpCode::Mod; return 20; }
    if (op == QLatin1String("^")) { code = OpCode::Pow; return 30; }
    return 0;
}

bool compileExpr(const QString &source, CompiledExpr &out, QString &error) {
    QList<ExprToken> tokens;
    if (!tokenizeExpr(source, tokens, error)) return false;
    if (tokens.isEmpty()) {
        error = QStringLiteral("empty expression");
        return false;
    }
    out.code.clear();

    enum class FrameKind { Expr, UnaryNeg, BinaryOp, Paren, FuncCall };
    struct Frame {
        FrameKind kind;
        int minPrec = 0;
        OpCode op = OpCode::Add;
        FuncSpec func{};
        QString funcName;
        int argc = 0;
    };

    QList<Frame> frames;
    frames.append({FrameKind::Expr, 0, OpCode::Add, {}, {}, 0});
    qsizetype idx = 0;
    bool needPrefix = true;

    while (!frames.isEmpty()) {
        if (needPrefix) {
            if (idx >= tokens.size()) {
                error = QStringLiteral("unexpected end of expression");
                return false;
            }
            const auto &tok = tokens.at(idx++);
            if (tok.kind == ExprToken::Kind::Number) {
                out.code.append({OpCode::PushConst, tok.number, {}, 0});
                needPrefix = false;
            } else if (tok.kind == ExprToken::Kind::Op && (tok.text == QLatin1String("+") || tok.text == QLatin1String("-"))) {
                if (tok.text == QLatin1String("-")) frames.append({FrameKind::UnaryNeg, 0, OpCode::Neg, {}, {}, 0});
                frames.append({FrameKind::Expr, 25, OpCode::Add, {}, {}, 0});
                needPrefix = true;
            } else if (tok.kind == ExprToken::Kind::LParen) {
                frames.append({FrameKind::Paren, 0, OpCode::Add, {}, {}, 0});
                frames.append({FrameKind::Expr, 0, OpCode::Add, {}, {}, 0});
                needPrefix = true;
            } else if (tok.kind == ExprToken::Kind::Ident) {
                const QString low = tok.text.toLower();
                const auto fnIt = mathFunctions().constFind(low);
                if (fnIt != mathFunctions().cend() && idx < tokens.size() && tokens.at(idx).kind == ExprToken::Kind::LParen) {
                    ++idx;
                    frames.append({FrameKind::FuncCall, 0, OpCode::Add, fnIt.value(), tok.text, 1});
                    frames.append({FrameKind::Expr, 0, OpCode::Add, {}, {}, 0});
                    needPrefix = true;
                } else {
                    out.code.append({OpCode::PushVar, 0.0, tok.text, 0});
                    needPrefix = false;
                }
            } else {
                error = QStringLiteral("unexpected token: %1").arg(tok.text);
                return false;
            }
            continue;
        }

        // Handle postfix '!' (factorial).
        while (idx < tokens.size() && tokens.at(idx).kind == ExprToken::Kind::Bang) {
            ++idx;
            out.code.append({OpCode::Fact, 0.0, {}, 0});
        }

        const Frame top = frames.last();
        if (top.kind == FrameKind::Expr) {
            if (idx < tokens.size()) {
                const auto &next = tokens.at(idx);
                const bool implicit = (next.kind == ExprToken::Kind::LParen
                                       || next.kind == ExprToken::Kind::Number
                                       || next.kind == ExprToken::Kind::Ident);
                OpCode opCode = OpCode::Mul;
                const int prec = implicit ? 20 : (next.kind == ExprToken::Kind::Op ? opPrecedence(next.text, opCode) : 0);
                if (prec > top.minPrec) {
                    if (!implicit) ++idx;
                    const int rhsMin = (opCode == OpCode::Pow) ? (prec - 1) : prec;
                    frames.append({FrameKind::BinaryOp, 0, opCode, {}, {}, 0});
                    frames.append({FrameKind::Expr, rhsMin, OpCode::Add, {}, {}, 0});
                    needPrefix = true;
                    continue;
                }
            }
            frames.removeLast();
        } else if (top.kind == FrameKind::UnaryNeg) {
            out.code.append({OpCode::Neg, 0.0, {}, 0});
            frames.removeLast();
        } else if (top.kind == FrameKind::BinaryOp) {
            out.code.append({top.op, 0.0, {}, 0});
            frames.removeLast();
        } else if (top.kind == FrameKind::Paren) {
            if (idx >= tokens.size() || tokens.at(idx).kind != ExprToken::Kind::RParen) {
                error = QStringLiteral("expected )");
                return false;
            }
            ++idx;
            frames.removeLast();
        } else if (top.kind == FrameKind::FuncCall) {
            if (idx < tokens.size() && tokens.at(idx).kind == ExprToken::Kind::Comma) {
                ++idx;
                frames.last().argc += 1;
                frames.append({FrameKind::Expr, 0, OpCode::Add, {}, {}, 0});
                needPrefix = true;
                continue;
            }
            if (idx >= tokens.size() || tokens.at(idx).kind != ExprToken::Kind::RParen) {
                error = QStringLiteral("expected )");
                return false;
            }
            ++idx;
            if (top.argc < top.func.minArgs || top.argc > top.func.maxArgs) {
                error = QStringLiteral("invalid argument count: %1").arg(top.funcName);
                return false;
            }
            out.code.append({top.func.op, 0.0, {}, top.argc});
            frames.removeLast();
        }
    }

    if (idx != tokens.size()) {
        error = QStringLiteral("unexpected token: %1").arg(tokens.at(idx).text);
        return false;
    }
    return true;
}

double evalFactorial(double v) {
    if (!std::isfinite(v) || v < 0.0) return std::numeric_limits<double>::quiet_NaN();
    double r = 1.0;
    const int limit = qMin(171, static_cast<int>(std::floor(v)));
    for (int i = 2; i <= limit; ++i) r *= static_cast<double>(i);
    return r;
}

double evalNthRoot(double a, double n) {
    const bool neg = n < 0.0;
    if (neg) n = -n;
    if (n == 0.0) return std::numeric_limits<double>::quiet_NaN();
    if (a < 0.0 && std::fmod(std::fabs(n), 2.0) != 1.0) return std::numeric_limits<double>::quiet_NaN();
    if (a == 0.0) return 0.0;
    if (!std::isfinite(a)) return neg ? 0.0 : a;
    double r = std::pow(std::fabs(a), 1.0 / n);
    if (a < 0.0) r = -r;
    return neg ? (1.0 / r) : r;
}

struct ScalarEnv {
    double x = 0.0;
    double y = 0.0;
    double t = 0.0;
    double theta = 0.0;
    const QHash<QString, double> *scope = nullptr;
};

double evalScalar(const CompiledExpr &expr, const ScalarEnv &env) {
    std::array<double, 256> st{};
    int sp = 0;
    for (const auto &ins : expr.code) {
        switch (ins.op) {
        case OpCode::PushConst:
            if (sp < 256) st[static_cast<size_t>(sp++)] = ins.value;
            break;
        case OpCode::PushVar: {
            double val = std::numeric_limits<double>::quiet_NaN();
            if (ins.varName == QLatin1String("x")) val = env.x;
            else if (ins.varName == QLatin1String("y")) val = env.y;
            else if (ins.varName == QLatin1String("t")) val = env.t;
            else if (ins.varName == QLatin1String("theta")) val = env.theta;
            else if (env.scope && env.scope->contains(ins.varName)) val = env.scope->value(ins.varName);
            else lookupConstant(ins.varName, val);
            if (sp < 256) st[static_cast<size_t>(sp++)] = val;
            break;
        }
        case OpCode::Neg: st[static_cast<size_t>(sp - 1)] = -st[static_cast<size_t>(sp - 1)]; break;
        case OpCode::Fact:
        case OpCode::Factorial: st[static_cast<size_t>(sp - 1)] = evalFactorial(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Add: --sp; st[static_cast<size_t>(sp - 1)] += st[static_cast<size_t>(sp)]; break;
        case OpCode::Sub: --sp; st[static_cast<size_t>(sp - 1)] -= st[static_cast<size_t>(sp)]; break;
        case OpCode::Mul: --sp; st[static_cast<size_t>(sp - 1)] *= st[static_cast<size_t>(sp)]; break;
        case OpCode::Div: --sp; st[static_cast<size_t>(sp - 1)] /= st[static_cast<size_t>(sp)]; break;
        case OpCode::Mod:
        case OpCode::ModFn: --sp; st[static_cast<size_t>(sp - 1)] = std::fmod(st[static_cast<size_t>(sp - 1)], st[static_cast<size_t>(sp)]); break;
        case OpCode::Pow:
        case OpCode::PowFn: --sp; st[static_cast<size_t>(sp - 1)] = std::pow(st[static_cast<size_t>(sp - 1)], st[static_cast<size_t>(sp)]); break;
        case OpCode::NthRoot: --sp; st[static_cast<size_t>(sp - 1)] = evalNthRoot(st[static_cast<size_t>(sp - 1)], st[static_cast<size_t>(sp)]); break;
        case OpCode::Atan2: --sp; st[static_cast<size_t>(sp - 1)] = std::atan2(st[static_cast<size_t>(sp - 1)], st[static_cast<size_t>(sp)]); break;
        case OpCode::Sin: st[static_cast<size_t>(sp - 1)] = std::sin(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Cos: st[static_cast<size_t>(sp - 1)] = std::cos(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Tan: st[static_cast<size_t>(sp - 1)] = std::tan(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Asin: st[static_cast<size_t>(sp - 1)] = std::asin(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Acos: st[static_cast<size_t>(sp - 1)] = std::acos(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Atan: st[static_cast<size_t>(sp - 1)] = std::atan(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Sinh: st[static_cast<size_t>(sp - 1)] = std::sinh(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Cosh: st[static_cast<size_t>(sp - 1)] = std::cosh(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Tanh: st[static_cast<size_t>(sp - 1)] = std::tanh(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Asinh: st[static_cast<size_t>(sp - 1)] = std::asinh(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Acosh: st[static_cast<size_t>(sp - 1)] = std::acosh(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Atanh: st[static_cast<size_t>(sp - 1)] = std::atanh(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Sqrt: st[static_cast<size_t>(sp - 1)] = std::sqrt(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Cbrt: st[static_cast<size_t>(sp - 1)] = std::cbrt(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Abs: st[static_cast<size_t>(sp - 1)] = std::fabs(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Exp: st[static_cast<size_t>(sp - 1)] = std::exp(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Log: st[static_cast<size_t>(sp - 1)] = std::log(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Log2: st[static_cast<size_t>(sp - 1)] = std::log2(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Log10: st[static_cast<size_t>(sp - 1)] = std::log10(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Floor: st[static_cast<size_t>(sp - 1)] = std::floor(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Ceil: st[static_cast<size_t>(sp - 1)] = std::ceil(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Round: st[static_cast<size_t>(sp - 1)] = std::floor(st[static_cast<size_t>(sp - 1)] + 0.5); break;
        case OpCode::Sign: {
            const double v = st[static_cast<size_t>(sp - 1)];
            st[static_cast<size_t>(sp - 1)] = std::isnan(v) ? v : (v > 0.0 ? 1.0 : (v < 0.0 ? -1.0 : 0.0));
            break;
        }
        case OpCode::Min: {
            const auto base = static_cast<size_t>(sp - ins.argc);
            double r = st[base];
            for (int k = 1; k < ins.argc; ++k) {
                const double v = st[base + static_cast<size_t>(k)];
                if (std::isnan(v) || v < r) r = v;
            }
            sp -= ins.argc - 1;
            st[static_cast<size_t>(sp - 1)] = r;
            break;
        }
        case OpCode::Max: {
            const auto base = static_cast<size_t>(sp - ins.argc);
            double r = st[base];
            for (int k = 1; k < ins.argc; ++k) {
                const double v = st[base + static_cast<size_t>(k)];
                if (std::isnan(v) || v > r) r = v;
            }
            sp -= ins.argc - 1;
            st[static_cast<size_t>(sp - 1)] = r;
            break;
        }
        }
    }
    return sp > 0 ? st[static_cast<size_t>(sp - 1)] : std::numeric_limits<double>::quiet_NaN();
}

// ---------- Sound Interval Arithmetic (matches interval-arithmetic) ----------

struct Interval {
    double lo = 0.0;
    double hi = 0.0;
    bool empty = false;
    bool whole = false;

    static Interval make(double a, double b) {
        if (std::isnan(a) || std::isnan(b) || a > b) return makeEmpty();
        if (std::isinf(a) && a < 0 && std::isinf(b) && b > 0) return makeWhole();
        return {a, b, false, false};
    }
    static Interval singleton(double v) {
        if (std::isnan(v)) return makeEmpty();
        return {v, v, false, false};
    }
    static Interval makeEmpty() { return {1.0, -1.0, true, false}; }
    static Interval makeWhole() {
        return {-std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(), false, true};
    }
    [[nodiscard]] bool zeroIn() const { return !empty && (whole || (lo <= 0.0 && hi >= 0.0)); }
};

Interval ivAdd(const Interval &a, const Interval &b) {
    if (a.empty || b.empty) return Interval::makeEmpty();
    if (a.whole || b.whole) return Interval::makeWhole();
    return Interval::make(a.lo + b.lo, a.hi + b.hi);
}

Interval ivSub(const Interval &a, const Interval &b) {
    if (a.empty || b.empty) return Interval::makeEmpty();
    if (a.whole || b.whole) return Interval::makeWhole();
    return Interval::make(a.lo - b.hi, a.hi - b.lo);
}

Interval ivNeg(const Interval &a) {
    if (a.empty || a.whole) return a;
    return Interval::make(-a.hi, -a.lo);
}

Interval ivMul(const Interval &a, const Interval &b) {
    if (a.empty || b.empty) return Interval::makeEmpty();
    if (a.whole || b.whole) {
        if ((!a.whole && a.lo == 0.0 && a.hi == 0.0) || (!b.whole && b.lo == 0.0 && b.hi == 0.0)) {
            return Interval::singleton(0.0);
        }
        return Interval::makeWhole();
    }
    const double p1 = a.lo * b.lo;
    const double p2 = a.lo * b.hi;
    const double p3 = a.hi * b.lo;
    const double p4 = a.hi * b.hi;
    return Interval::make(std::min({p1, p2, p3, p4}), std::max({p1, p2, p3, p4}));
}

Interval ivDiv(const Interval &a, const Interval &b) {
    if (a.empty || b.empty) return Interval::makeEmpty();
    if (b.zeroIn()) {
        if (!b.whole && b.lo == 0.0 && b.hi == 0.0) return Interval::makeEmpty();
        return Interval::makeWhole();
    }
    if (a.whole) return Interval::makeWhole();
    const Interval inv = Interval::make(1.0 / b.hi, 1.0 / b.lo);
    return ivMul(a, inv);
}

Interval ivPowInt(const Interval &a, int n) {
    if (a.empty) return Interval::makeEmpty();
    if (n == 0) return Interval::singleton(1.0);
    const bool neg = n < 0;
    const int p = neg ? -n : n;
    Interval res;
    if (a.whole) {
        res = (p % 2 == 0) ? Interval::make(0.0, std::numeric_limits<double>::infinity()) : Interval::makeWhole();
    } else if (p % 2 == 0) {
        if (a.lo >= 0.0) res = Interval::make(std::pow(a.lo, p), std::pow(a.hi, p));
        else if (a.hi <= 0.0) res = Interval::make(std::pow(a.hi, p), std::pow(a.lo, p));
        else res = Interval::make(0.0, std::pow(std::max(-a.lo, a.hi), p));
    } else {
        res = Interval::make(std::pow(a.lo, p), std::pow(a.hi, p));
    }
    return neg ? ivDiv(Interval::singleton(1.0), res) : res;
}

Interval ivLog(const Interval &a) {
    if (a.empty) return Interval::makeEmpty();
    if (a.whole) return Interval::makeWhole();
    if (a.hi <= 0.0) return Interval::makeEmpty();
    const double lo = a.lo <= 0.0 ? -std::numeric_limits<double>::infinity() : std::log(a.lo);
    return Interval::make(lo, std::log(a.hi));
}

Interval ivExp(const Interval &a) {
    if (a.empty) return Interval::makeEmpty();
    if (a.whole) return Interval::make(0.0, std::numeric_limits<double>::infinity());
    return Interval::make(std::exp(a.lo), std::exp(a.hi));
}

Interval ivPow(const Interval &a, const Interval &b) {
    if (a.empty || b.empty) return Interval::makeEmpty();
    if (!b.whole && b.lo == b.hi) {
        const double rounded = std::round(b.lo);
        if (std::fabs(b.lo - rounded) < 1e-12 && std::fabs(rounded) <= 1000.0) {
            return ivPowInt(a, static_cast<int>(rounded));
        }
    }
    return ivExp(ivMul(b, ivLog(a)));
}

Interval ivSin(const Interval &a) {
    if (a.empty) return Interval::makeEmpty();
    if (a.whole || (a.hi - a.lo) >= kTwoPi) return Interval::make(-1.0, 1.0);
    double lo = std::min(std::sin(a.lo), std::sin(a.hi));
    double hi = std::max(std::sin(a.lo), std::sin(a.hi));
    const double kMax = std::ceil((a.lo - kHalfPi) / kTwoPi);
    if (kHalfPi + kMax * kTwoPi <= a.hi) hi = 1.0;
    const double kMin = std::ceil((a.lo + kHalfPi) / kTwoPi);
    if (-kHalfPi + kMin * kTwoPi <= a.hi) lo = -1.0;
    return Interval::make(lo, hi);
}

Interval ivCos(const Interval &a) {
    return ivSin(ivAdd(a, Interval::singleton(kHalfPi)));
}

Interval ivTan(const Interval &a) {
    if (a.empty) return Interval::makeEmpty();
    if (a.whole || (a.hi - a.lo) >= kPi) return Interval::makeWhole();
    const double k = std::ceil((a.lo - kHalfPi) / kPi);
    if (kHalfPi + k * kPi <= a.hi) return Interval::makeWhole();
    return Interval::make(std::tan(a.lo), std::tan(a.hi));
}

Interval evalInterval(const CompiledExpr &expr, const Interval &xIv, const Interval &yIv,
                      const QHash<QString, double> *scope) {
    std::array<Interval, 256> st{};
    int sp = 0;
    for (const auto &ins : expr.code) {
        switch (ins.op) {
        case OpCode::PushConst:
            if (sp < 256) st[static_cast<size_t>(sp++)] = Interval::singleton(ins.value);
            break;
        case OpCode::PushVar: {
            Interval val = Interval::makeEmpty();
            if (ins.varName == QLatin1String("x")) val = xIv;
            else if (ins.varName == QLatin1String("y")) val = yIv;
            else if (scope && scope->contains(ins.varName)) val = Interval::singleton(scope->value(ins.varName));
            else {
                double c = 0.0;
                if (lookupConstant(ins.varName, c)) val = Interval::singleton(c);
            }
            if (sp < 256) st[static_cast<size_t>(sp++)] = val;
            break;
        }
        case OpCode::Neg: st[static_cast<size_t>(sp - 1)] = ivNeg(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Add: --sp; st[static_cast<size_t>(sp - 1)] = ivAdd(st[static_cast<size_t>(sp - 1)], st[static_cast<size_t>(sp)]); break;
        case OpCode::Sub: --sp; st[static_cast<size_t>(sp - 1)] = ivSub(st[static_cast<size_t>(sp - 1)], st[static_cast<size_t>(sp)]); break;
        case OpCode::Mul: --sp; st[static_cast<size_t>(sp - 1)] = ivMul(st[static_cast<size_t>(sp - 1)], st[static_cast<size_t>(sp)]); break;
        case OpCode::Div: --sp; st[static_cast<size_t>(sp - 1)] = ivDiv(st[static_cast<size_t>(sp - 1)], st[static_cast<size_t>(sp)]); break;
        case OpCode::Pow:
        case OpCode::PowFn: --sp; st[static_cast<size_t>(sp - 1)] = ivPow(st[static_cast<size_t>(sp - 1)], st[static_cast<size_t>(sp)]); break;
        case OpCode::Mod:
        case OpCode::ModFn: {
            --sp;
            const auto &a = st[static_cast<size_t>(sp - 1)];
            const auto &b = st[static_cast<size_t>(sp)];
            if (a.empty || b.empty) st[static_cast<size_t>(sp - 1)] = Interval::makeEmpty();
            else if (b.zeroIn() || a.whole || b.whole) st[static_cast<size_t>(sp - 1)] = Interval::makeWhole();
            else {
                const double m = std::max(std::fabs(b.lo), std::fabs(b.hi));
                const double qLo = std::floor(a.lo / m);
                const double qHi = std::floor(a.hi / m);
                if (qLo == qHi) st[static_cast<size_t>(sp - 1)] = Interval::make(std::fmod(a.lo, b.hi), std::fmod(a.hi, b.lo));
                else st[static_cast<size_t>(sp - 1)] = Interval::make(-m, m);
            }
            break;
        }
        case OpCode::Sin: st[static_cast<size_t>(sp - 1)] = ivSin(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Cos: st[static_cast<size_t>(sp - 1)] = ivCos(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Tan: st[static_cast<size_t>(sp - 1)] = ivTan(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Exp: st[static_cast<size_t>(sp - 1)] = ivExp(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Log: st[static_cast<size_t>(sp - 1)] = ivLog(st[static_cast<size_t>(sp - 1)]); break;
        case OpCode::Log2: st[static_cast<size_t>(sp - 1)] = ivDiv(ivLog(st[static_cast<size_t>(sp - 1)]), Interval::singleton(std::log(2.0))); break;
        case OpCode::Log10: st[static_cast<size_t>(sp - 1)] = ivDiv(ivLog(st[static_cast<size_t>(sp - 1)]), Interval::singleton(std::log(10.0))); break;
        case OpCode::Sqrt: {
            const auto &a = st[static_cast<size_t>(sp - 1)];
            if (a.empty || (!a.whole && a.hi < 0.0)) st[static_cast<size_t>(sp - 1)] = Interval::makeEmpty();
            else if (a.whole) st[static_cast<size_t>(sp - 1)] = Interval::make(0.0, std::numeric_limits<double>::infinity());
            else st[static_cast<size_t>(sp - 1)] = Interval::make(std::sqrt(std::max(0.0, a.lo)), std::sqrt(a.hi));
            break;
        }
        case OpCode::Cbrt: {
            const auto &a = st[static_cast<size_t>(sp - 1)];
            if (!a.empty && !a.whole) st[static_cast<size_t>(sp - 1)] = Interval::make(std::cbrt(a.lo), std::cbrt(a.hi));
            break;
        }
        case OpCode::NthRoot: {
            --sp;
            const auto &a = st[static_cast<size_t>(sp - 1)];
            const auto &n = st[static_cast<size_t>(sp)];
            if (a.empty || n.empty || n.whole || n.lo != n.hi) st[static_cast<size_t>(sp - 1)] = Interval::makeEmpty();
            else if (a.whole) st[static_cast<size_t>(sp - 1)] = Interval::makeWhole();
            else {
                const double r1 = evalNthRoot(a.lo, n.lo);
                const double r2 = evalNthRoot(a.hi, n.lo);
                if (std::isnan(r1) && std::isnan(r2)) st[static_cast<size_t>(sp - 1)] = Interval::makeEmpty();
                else if (std::isnan(r1)) st[static_cast<size_t>(sp - 1)] = Interval::make(0.0, r2);
                else st[static_cast<size_t>(sp - 1)] = Interval::make(std::min(r1, r2), std::max(r1, r2));
            }
            break;
        }
        case OpCode::Abs: {
            const auto &a = st[static_cast<size_t>(sp - 1)];
            if (a.empty) break;
            if (a.whole) st[static_cast<size_t>(sp - 1)] = Interval::make(0.0, std::numeric_limits<double>::infinity());
            else if (a.lo >= 0.0) break;
            else if (a.hi <= 0.0) st[static_cast<size_t>(sp - 1)] = Interval::make(-a.hi, -a.lo);
            else st[static_cast<size_t>(sp - 1)] = Interval::make(0.0, std::max(-a.lo, a.hi));
            break;
        }
        case OpCode::Asin: {
            const auto &a = st[static_cast<size_t>(sp - 1)];
            if (a.empty) break;
            const double lo = a.whole ? -1.0 : std::max(-1.0, a.lo);
            const double hi = a.whole ? 1.0 : std::min(1.0, a.hi);
            st[static_cast<size_t>(sp - 1)] = lo > hi ? Interval::makeEmpty() : Interval::make(std::asin(lo), std::asin(hi));
            break;
        }
        case OpCode::Acos: {
            const auto &a = st[static_cast<size_t>(sp - 1)];
            if (a.empty) break;
            const double lo = a.whole ? -1.0 : std::max(-1.0, a.lo);
            const double hi = a.whole ? 1.0 : std::min(1.0, a.hi);
            st[static_cast<size_t>(sp - 1)] = lo > hi ? Interval::makeEmpty() : Interval::make(std::acos(hi), std::acos(lo));
            break;
        }
        case OpCode::Atan: {
            const auto &a = st[static_cast<size_t>(sp - 1)];
            if (a.empty) break;
            st[static_cast<size_t>(sp - 1)] = a.whole ? Interval::make(-kHalfPi, kHalfPi) : Interval::make(std::atan(a.lo), std::atan(a.hi));
            break;
        }
        case OpCode::Sinh: {
            const auto &a = st[static_cast<size_t>(sp - 1)];
            if (!a.empty && !a.whole) st[static_cast<size_t>(sp - 1)] = Interval::make(std::sinh(a.lo), std::sinh(a.hi));
            break;
        }
        case OpCode::Cosh: {
            const auto &a = st[static_cast<size_t>(sp - 1)];
            if (a.empty) break;
            if (a.whole) st[static_cast<size_t>(sp - 1)] = Interval::make(1.0, std::numeric_limits<double>::infinity());
            else if (a.lo >= 0.0) st[static_cast<size_t>(sp - 1)] = Interval::make(std::cosh(a.lo), std::cosh(a.hi));
            else if (a.hi <= 0.0) st[static_cast<size_t>(sp - 1)] = Interval::make(std::cosh(a.hi), std::cosh(a.lo));
            else st[static_cast<size_t>(sp - 1)] = Interval::make(1.0, std::cosh(std::max(-a.lo, a.hi)));
            break;
        }
        case OpCode::Tanh: {
            const auto &a = st[static_cast<size_t>(sp - 1)];
            if (a.empty) break;
            st[static_cast<size_t>(sp - 1)] = a.whole ? Interval::make(-1.0, 1.0) : Interval::make(std::tanh(a.lo), std::tanh(a.hi));
            break;
        }
        case OpCode::Asinh: {
            const auto &a = st[static_cast<size_t>(sp - 1)];
            if (!a.empty && !a.whole) st[static_cast<size_t>(sp - 1)] = Interval::make(std::asinh(a.lo), std::asinh(a.hi));
            break;
        }
        case OpCode::Acosh: {
            const auto &a = st[static_cast<size_t>(sp - 1)];
            if (a.empty || (!a.whole && a.hi < 1.0)) st[static_cast<size_t>(sp - 1)] = Interval::makeEmpty();
            else if (a.whole) st[static_cast<size_t>(sp - 1)] = Interval::make(0.0, std::numeric_limits<double>::infinity());
            else st[static_cast<size_t>(sp - 1)] = Interval::make(std::acosh(std::max(1.0, a.lo)), std::acosh(a.hi));
            break;
        }
        case OpCode::Atanh: {
            const auto &a = st[static_cast<size_t>(sp - 1)];
            if (a.empty) break;
            const double lo = a.whole ? -1.0 : std::max(-1.0, a.lo);
            const double hi = a.whole ? 1.0 : std::min(1.0, a.hi);
            if (lo >= hi) st[static_cast<size_t>(sp - 1)] = Interval::makeEmpty();
            else st[static_cast<size_t>(sp - 1)] = Interval::make(std::atanh(lo), std::atanh(hi));
            break;
        }
        case OpCode::Floor: {
            const auto &a = st[static_cast<size_t>(sp - 1)];
            if (!a.empty && !a.whole) st[static_cast<size_t>(sp - 1)] = Interval::make(std::floor(a.lo), std::floor(a.hi));
            break;
        }
        case OpCode::Ceil: {
            const auto &a = st[static_cast<size_t>(sp - 1)];
            if (!a.empty && !a.whole) st[static_cast<size_t>(sp - 1)] = Interval::make(std::ceil(a.lo), std::ceil(a.hi));
            break;
        }
        case OpCode::Round: {
            const auto &a = st[static_cast<size_t>(sp - 1)];
            if (!a.empty && !a.whole) st[static_cast<size_t>(sp - 1)] = Interval::make(std::floor(a.lo + 0.5), std::floor(a.hi + 0.5));
            break;
        }
        case OpCode::Sign: {
            const auto &a = st[static_cast<size_t>(sp - 1)];
            if (a.empty) break;
            if (a.whole) st[static_cast<size_t>(sp - 1)] = Interval::make(-1.0, 1.0);
            else st[static_cast<size_t>(sp - 1)] = Interval::make(a.lo > 0 ? 1.0 : (a.lo < 0 ? -1.0 : 0.0),
                                                                 a.hi > 0 ? 1.0 : (a.hi < 0 ? -1.0 : 0.0));
            break;
        }
        case OpCode::Fact:
        case OpCode::Factorial: {
            const auto &a = st[static_cast<size_t>(sp - 1)];
            if (a.empty || a.whole || a.hi < 0.0) st[static_cast<size_t>(sp - 1)] = Interval::makeEmpty();
            else st[static_cast<size_t>(sp - 1)] = Interval::make(evalFactorial(std::max(0.0, a.lo)), evalFactorial(a.hi));
            break;
        }
        case OpCode::Atan2: {
            --sp;
            const auto &a = st[static_cast<size_t>(sp - 1)];
            const auto &b = st[static_cast<size_t>(sp)];
            if (a.empty || b.empty) st[static_cast<size_t>(sp - 1)] = Interval::makeEmpty();
            else if (a.whole || b.whole || (a.zeroIn() && b.zeroIn())) st[static_cast<size_t>(sp - 1)] = Interval::make(-kPi, kPi);
            else {
                const double r1 = std::atan2(a.lo, b.lo);
                const double r2 = std::atan2(a.lo, b.hi);
                const double r3 = std::atan2(a.hi, b.lo);
                const double r4 = std::atan2(a.hi, b.hi);
                st[static_cast<size_t>(sp - 1)] = Interval::make(std::min({r1, r2, r3, r4}), std::max({r1, r2, r3, r4}));
            }
            break;
        }
        case OpCode::Min: {
            const auto base = static_cast<size_t>(sp - ins.argc);
            Interval r = st[base];
            for (int k = 1; k < ins.argc; ++k) {
                const auto &v = st[base + static_cast<size_t>(k)];
                if (r.empty || v.empty) { r = Interval::makeEmpty(); break; }
                r = Interval::make(std::min(r.lo, v.lo), std::min(r.hi, v.hi));
            }
            sp -= ins.argc - 1;
            st[static_cast<size_t>(sp - 1)] = r;
            break;
        }
        case OpCode::Max: {
            const auto base = static_cast<size_t>(sp - ins.argc);
            Interval r = st[base];
            for (int k = 1; k < ins.argc; ++k) {
                const auto &v = st[base + static_cast<size_t>(k)];
                if (r.empty || v.empty) { r = Interval::makeEmpty(); break; }
                r = Interval::make(std::max(r.lo, v.lo), std::max(r.hi, v.hi));
            }
            sp -= ins.argc - 1;
            st[static_cast<size_t>(sp - 1)] = r;
            break;
        }
        }
    }
    return sp > 0 ? st[static_cast<size_t>(sp - 1)] : Interval::makeEmpty();
}

// ---------- D3 ticks & formatting ----------

double tickIncrement(double start, double stop, int count) {
    const double step = (stop - start) / std::max(0, count);
    const double power = std::floor(std::log10(step));
    const double error = step / std::pow(10.0, power);
    const double factor = error >= std::sqrt(50.0) ? 10.0
        : (error >= std::sqrt(10.0) ? 5.0 : (error >= std::sqrt(2.0) ? 2.0 : 1.0));
    if (power < 0.0) {
        double inc = std::pow(10.0, -power) / factor;
        if (!std::isfinite(inc)) return 0.0;
        return -inc;
    }
    return std::pow(10.0, power) * factor;
}

QList<double> d3LinearTicks(double start, double stop, int count) {
    QList<double> ticks;
    if (start == stop && count > 0) {
        ticks.append(start);
        return ticks;
    }
    const bool reverse = stop < start;
    if (reverse) std::swap(start, stop);
    const double step = tickIncrement(start, stop, count);
    if (step == 0.0 || !std::isfinite(step)) return ticks;
    if (step > 0.0) {
        const double r0 = std::round(start / step);
        const double r1 = std::round(stop / step);
        const auto s0 = static_cast<long long>(r0 * step < start ? r0 + 1.0 : r0);
        const auto s1 = static_cast<long long>(r1 * step > stop ? r1 - 1.0 : r1);
        const long long n = s1 - s0 + 1;
        if (n > 0 && n < 1000) {
            ticks.reserve(static_cast<qsizetype>(n));
            for (long long i = 0; i < n; ++i) ticks.append(static_cast<double>(s0 + i) * step);
        }
    } else {
        const double negStep = -step;
        const double r0 = std::round(start * negStep);
        const double r1 = std::round(stop * negStep);
        const auto s0 = static_cast<long long>(r0 / negStep < start ? r0 + 1.0 : r0);
        const auto s1 = static_cast<long long>(r1 / negStep > stop ? r1 - 1.0 : r1);
        const long long n = s1 - s0 + 1;
        if (n > 0 && n < 1000) {
            ticks.reserve(static_cast<qsizetype>(n));
            for (long long i = 0; i < n; ++i) ticks.append(static_cast<double>(s0 + i) / negStep);
        }
    }
    if (reverse) std::reverse(ticks.begin(), ticks.end());
    return ticks;
}

QList<double> d3LogTicks(double start, double stop) {
    QList<double> ticks;
    if (!(start > 0.0 && stop > 0.0)) return ticks;
    const bool reverse = stop < start;
    if (reverse) std::swap(start, stop);
    const auto i0 = static_cast<int>(std::floor(std::log10(start)));
    const auto i1 = static_cast<int>(std::ceil(std::log10(stop)));
    for (int i = i0; i <= i1 && ticks.size() < 200; ++i) {
        const double p = std::pow(10.0, i);
        for (int k = 1; k < 10; ++k) {
            const double t = p * static_cast<double>(k);
            if (t < start - 1e-12) continue;
            if (t > stop + 1e-12) break;
            ticks.append(t);
        }
    }
    if (reverse) std::reverse(ticks.begin(), ticks.end());
    return ticks;
}

QString formatTick(double value) {
    if (std::fabs(value) < 1e-12) return QStringLiteral("0");
    if (std::fabs(value) - std::floor(std::fabs(value)) > 1e-9) {
        return QString::number(value, 'g', 12);
    }
    static constexpr std::array<const char *, 17> kPrefixes = {
        "y", "z", "a", "f", "p", "n", "\xC2\xB5", "m", "", "k", "M", "G", "T", "P", "E", "Z", "Y"
    };
    const double absV = std::fabs(value);
    int exp3 = static_cast<int>(std::floor(std::log10(absV) / 3.0));
    exp3 = qBound(-8, exp3, 8);
    const double scaled = value / std::pow(1000.0, exp3);
    QString num = QString::number(scaled, 'g', 6);
    if (num == QLatin1String("-0")) num = QStringLiteral("0");
    const int prefixIdx = exp3 + 8;
    return num + QString::fromUtf8(kPrefixes[static_cast<size_t>(prefixIdx)]);
}

QFont makeSansFont(qreal px, bool bold = false) {
    QFont font;
    QStringList families;
    for (const auto *family : {"PingFang SC", "Microsoft YaHei UI", "Noto Sans CJK SC", "Arial", "Liberation Sans", "DejaVu Sans"}) {
        if (QFontDatabase::hasFamily(QLatin1String(family))) families.append(QLatin1String(family));
    }
    if (!families.isEmpty()) font.setFamilies(families);
    font.setPixelSize(qMax(1, qRound(px)));
    font.setBold(bold);
    font.setHintingPreference(QFont::PreferNoHinting);
    return font;
}

QFont makeLabelFont(qreal px, bool bold = false) {
    return makeSansFont(px, bold);
}

QList<double> sampleSpace(bool isLog, double a, double b, int n) {
    QList<double> pts;
    if (n < 2) n = 2;
    pts.reserve(n);
    if (isLog && a > 0.0 && b > 0.0) {
        const double la = std::log10(a);
        const double lb = std::log10(b);
        for (int i = 0; i < n; ++i) {
            pts.append(std::pow(10.0, la + (lb - la) * static_cast<double>(i) / static_cast<double>(n - 1)));
        }
    } else {
        for (int i = 0; i < n; ++i) {
            pts.append(a + (b - a) * static_cast<double>(i) / static_cast<double>(n - 1));
        }
    }
    return pts;
}

int sgn(double v) { return v < 0.0 ? -1 : (v > 0.0 ? 1 : 0); }

struct AxisSpec {
    bool isLog = false;
    bool invert = false;
    bool sticky = false;
    bool hasDomain = false;
    double d0 = -6.0;
    double d1 = 6.0;
    QString label;
};

struct AnnotationSpec {
    bool hasX = false;
    double value = 0.0;
    QString text;
};

struct DerivativeSpec {
    bool present = false;
    CompiledExpr expr;
    bool hasX0 = false;
    double x0 = 0.0;
    bool updateOnMouseMove = false;
};

struct SecantSpec {
    double x0 = 0.0;
    bool hasX1 = false;
    double x1 = 0.0;
    bool updateOnMouseMove = false;
};

struct DatumSpec {
    int index = 0;
    QString fnType = QStringLiteral("linear");
    QString graphType = QStringLiteral("interval");
    QString sampler = QStringLiteral("interval");
    QString title;
    QColor color;
    bool closed = false;
    bool skipTip = false;
    bool hasRange = false;
    double r0 = 0.0;
    double r1 = 0.0;
    int nSamples = 0;
    CompiledExpr fnExpr;
    CompiledExpr xExpr;
    CompiledExpr yExpr;
    CompiledExpr rExpr;
    QList<QPointF> points;
    QPointF vector;
    QPointF offset;
    QPointF location;
    QString text;
    QHash<QString, double> scope;
    DerivativeSpec derivative;
    QList<SecantSpec> secants;
    QVariantMap attr;
};

struct Scale {
    double d0 = 0.0;
    double d1 = 1.0;
    double r0 = 0.0;
    double r1 = 1.0;
    bool isLog = false;

    [[nodiscard]] double map(double v) const {
        if (isLog) {
            if (!(v > 0.0) || !(d0 > 0.0) || !(d1 > 0.0)) return std::numeric_limits<double>::quiet_NaN();
            const double t = (std::log10(v) - std::log10(d0)) / (std::log10(d1) - std::log10(d0));
            return r0 + t * (r1 - r0);
        }
        return r0 + (v - d0) / (d1 - d0) * (r1 - r0);
    }

    [[nodiscard]] double invert(double p) const {
        const double t = (p - r0) / (r1 - r0);
        if (isLog && d0 > 0.0 && d1 > 0.0) {
            return std::pow(10.0, std::log10(d0) + t * (std::log10(d1) - std::log10(d0)));
        }
        return d0 + t * (d1 - d0);
    }
};

void applyPenAttr(QPen &pen, qreal &opacity, const QVariantMap &attr) {
    if (attr.contains(QStringLiteral("stroke"))) {
        const QColor c(attr.value(QStringLiteral("stroke")).toString());
        if (c.isValid()) pen.setColor(c);
    }
    if (attr.contains(QStringLiteral("stroke-width"))) {
        bool ok = false;
        const double w = attr.value(QStringLiteral("stroke-width")).toDouble(&ok);
        if (ok && w >= 0.0) pen.setWidthF(w);
    }
    if (attr.contains(QStringLiteral("stroke-dasharray"))) {
        const QString raw = attr.value(QStringLiteral("stroke-dasharray")).toString();
        QList<qreal> dashes;
        for (const auto &part : raw.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            bool ok = false;
            const double d = part.trimmed().toDouble(&ok);
            if (ok && d > 0.0) dashes.append(d / qMax<qreal>(1.0, pen.widthF()));
        }
        if (dashes.size() == 1) dashes.append(dashes.first());
        if (dashes.size() >= 2) pen.setDashPattern(dashes);
    }
    if (attr.contains(QStringLiteral("opacity"))) {
        bool ok = false;
        const double op = attr.value(QStringLiteral("opacity")).toDouble(&ok);
        if (ok) opacity = qBound<qreal>(0.0, op, 1.0);
    }
}

void drawArrowhead(QPainter &painter, const QPointF &from, const QPointF &to, const QColor &color) {
    const double angle = std::atan2(to.y() - from.y(), to.x() - from.x());
    painter.save();
    painter.translate(to);
    painter.rotate(qRadiansToDegrees(angle));
    QPainterPath arrow;
    arrow.moveTo(0.0, 0.0);
    arrow.lineTo(-9.5, -4.2);
    arrow.lineTo(-7.4, 0.0);
    arrow.lineTo(-9.5, 4.2);
    arrow.closeSubpath();
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawPath(arrow);
    painter.restore();
}

void drawPolylineSegments(QPainter &painter, const QList<QList<QPointF>> &segments,
                          const Scale &xScale, const Scale &yScale,
                          const QColor &color, bool closed, bool skipBoundsCheck,
                          bool isVector, qreal baseOpacity, const QVariantMap &attr,
                          qreal defaultWidth = 2.0, bool dashed = false) {
    const double rMin = std::min(yScale.r0, yScale.r1);
    const double rMax = std::max(yScale.r0, yScale.r1);
    const double span = rMax - rMin;
    const double clampLo = skipBoundsCheck ? -kJsMaxSafeInt : (rMin - 1e6 * span);
    const double clampHi = skipBoundsCheck ? kJsMaxSafeInt : (rMax + 1e6 * span);

    QPen pen(color, defaultWidth, dashed ? Qt::DashLine : Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    if (dashed) pen.setDashPattern({5.0, 4.0});
    qreal opacity = baseOpacity;
    applyPenAttr(pen, opacity, attr);

    const double yZero = qBound(clampLo, yScale.map(0.0), clampHi);

    painter.save();
    painter.setOpacity(opacity);
    for (const auto &seg : segments) {
        if (seg.size() < 2) continue;
        QPainterPath linePath;
        bool started = false;
        QPointF firstPx;
        QPointF lastPx;
        QPointF prevPx;
        for (const auto &pt : seg) {
            const double px = xScale.map(pt.x());
            const double rawPy = yScale.map(pt.y());
            if (!std::isfinite(px) || !std::isfinite(rawPy)) {
                started = false;
                continue;
            }
            const double py = qBound(clampLo, rawPy, clampHi);
            const QPointF mapped(px, py);
            if (!started) {
                linePath.moveTo(mapped);
                firstPx = mapped;
                started = true;
            } else {
                prevPx = lastPx;
                linePath.lineTo(mapped);
            }
            lastPx = mapped;
        }
        if (!started) continue;
        if (closed) {
            QPainterPath area = linePath;
            area.lineTo(lastPx.x(), yZero);
            area.lineTo(firstPx.x(), yZero);
            area.closeSubpath();
            QColor fillColor = color;
            fillColor.setAlphaF(0.18F);
            painter.setPen(Qt::NoPen);
            painter.setBrush(fillColor);
            painter.drawPath(area);
        }
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(linePath);
        if (isVector) drawArrowhead(painter, prevPx, lastPx, pen.color());
    }
    painter.restore();
}

// Built-in asymptote bisection (iterative port of function-plot 7777).
bool checkAsymptote(const QPointF &p0, const QPointF &p1, const DatumSpec &d, int deltaSign,
                    QPointF &out0, QPointF &out1) {
    QPointF a = p0;
    QPointF b = p1;
    for (int iter = 0; iter < 3; ++iter) {
        const auto xs = sampleSpace(false, a.x(), b.x(), 10);
        bool hasPrev = false;
        double prevX = 0.0;
        double prevY = 0.0;
        bool narrowed = false;
        for (double x : xs) {
            const double y = evalScalar(d.fnExpr, {x, 0.0, 0.0, 0.0, &d.scope});
            if (hasPrev && std::isfinite(y) && std::isfinite(prevY)) {
                if (sgn(y - prevY) == deltaSign) {
                    a = QPointF(prevX, prevY);
                    b = QPointF(x, y);
                    narrowed = true;
                    break;
                }
            }
            prevX = x;
            prevY = y;
            hasPrev = std::isfinite(y);
        }
        if (!narrowed) {
            out0 = a;
            out1 = b;
            return false;
        }
    }
    out0 = a;
    out1 = b;
    return true;
}

QList<QList<QPointF>> sampleBuiltInLinear(const DatumSpec &d, const AxisSpec &xAxis,
                                          double r0, double r1, int nSamples, const Scale &yScale) {
    const auto xs = sampleSpace(xAxis.isLog, r0, r1, nSamples);
    const double yLo = std::min(yScale.d0, yScale.d1) - kJsMaxSafeInt;
    const double yHi = std::max(yScale.d0, yScale.d1) + kJsMaxSafeInt;
    QList<QPointF> raw;
    raw.reserve(xs.size());
    for (double x : xs) {
        const double y = evalScalar(d.fnExpr, {x, 0.0, 0.0, 0.0, &d.scope});
        if (std::isfinite(x) && std::isfinite(y)) {
            raw.append(QPointF(x, qBound(yLo, y, yHi)));
        }
    }
    QList<QList<QPointF>> out;
    if (raw.isEmpty()) return out;
    QList<QPointF> cur{raw.first()};
    int prevSign = 0;
    double prevDx = kJsMaxSafeInt;
    for (qsizetype i = 1; i < raw.size(); ++i) {
        const double dy = raw.at(i).y() - raw.at(i - 1).y();
        const int ds = sgn(dy);
        if (cur.size() >= 2 && prevSign != ds && std::fabs(dy / prevDx) > 1.0) {
            QPointF d0;
            QPointF d1;
            if (checkAsymptote(raw.at(i - 1), raw.at(i), d, ds, d0, d1)) {
                cur.last() = QPointF(d0.x(), qBound(yLo, d0.y(), yHi));
                out.append(std::move(cur));
                cur = {QPointF(d1.x(), qBound(yLo, d1.y(), yHi))};
            } else {
                cur.append(raw.at(i));
            }
        } else {
            cur.append(raw.at(i));
        }
        if (cur.size() > 1) {
            prevDx = cur.at(cur.size() - 1).x() - cur.at(cur.size() - 2).x();
            prevSign = ds;
        }
    }
    if (!cur.isEmpty()) out.append(std::move(cur));
    return out;
}

} // namespace

FunctionPlotRenderer::Result FunctionPlotRenderer::render(const QString &source,
                                                          qreal availableWidth,
                                                          bool interactive,
                                                          qreal scale,
                                                          qreal zoom,
                                                          const InteractiveState *overrideState,
                                                          bool encodePng) {
    Result out;

    // Strip optional trailing comma (matching plot.js: source.replace(/,\s*$/, '')).
    QString trimmed = source;
    qsizetype end = trimmed.size();
    while (end > 0 && trimmed.at(end - 1).isSpace()) --end;
    if (end > 0 && trimmed.at(end - 1) == QLatin1Char(',')) trimmed = trimmed.left(end - 1);

    QVariant parsed;
    QString parseError;
    Json5Parser parser(trimmed);
    if (!parser.parse(parsed, parseError)) {
        out.error = parseError;
        return out;
    }

    if (parsed.typeId() != QMetaType::QVariantMap) {
        out.error = QStringLiteral("function-plot: expected an object with a non-empty data array");
        return out;
    }
    QVariantMap options = parsed.toMap();
    if (!options.contains(QStringLiteral("data"))
        || options.value(QStringLiteral("data")).typeId() != QMetaType::QVariantList
        || options.value(QStringLiteral("data")).toList().isEmpty()) {
        out.error = QStringLiteral("function-plot: expected an object with a non-empty data array");
        return out;
    }

    // Validate controlled dimensions (width, height).
    qreal width = qMax<qreal>(1.0, (std::isfinite(availableWidth) && availableWidth > 0.0) ? availableWidth : 800.0);
    qreal height = 400.0;
    for (const auto *key : {"width", "height"}) {
        const QString k = QLatin1String(key);
        if (options.contains(k)) {
            const auto &v = options.value(k);
            if (!isVariantNumber(v)) {
                out.error = QStringLiteral("function-plot: invalid %1").arg(k);
                return out;
            }
            const double num = v.toDouble();
            if (!std::isfinite(num) || num <= 0.0) {
                out.error = QStringLiteral("function-plot: invalid %1").arg(k);
                return out;
            }
            if (k == QLatin1String("width")) width = num;
            else height = num;
        }
    }

    // Strip controlled fields silently (exact match to plot.js).
    for (const auto *key : {"target", "id", "plugins", "xDomain", "yDomain"}) {
        options.remove(QLatin1String(key));
    }

    const bool disableZoom = !interactive
        || !(options.contains(QStringLiteral("disableZoom"))
             && options.value(QStringLiteral("disableZoom")).typeId() == QMetaType::Bool
             && !options.value(QStringLiteral("disableZoom")).toBool());
    out.interactive = !disableZoom;

    const QString coordSys = options.value(QStringLiteral("coordinateSystem"), QStringLiteral("cartesian")).toString();
    if (coordSys != QLatin1String("cartesian") && coordSys != QLatin1String("polar")) {
        out.error = QStringLiteral("unsupported coordinate system %1").arg(coordSys);
        return out;
    }
    const bool isPolarCoord = (coordSys == QLatin1String("polar"));
    const QString title = options.value(QStringLiteral("title")).toString();
    const bool grid = options.value(QStringLiteral("grid")).toBool();

    const qreal mLeft = isPolarCoord ? 0.0 : 40.0;
    const qreal mRight = isPolarCoord ? 0.0 : 20.0;
    const qreal mTop = isPolarCoord ? 0.0 : (title.isEmpty() ? 20.0 : 40.0);
    const qreal mBottom = isPolarCoord ? 0.0 : 20.0;
    const qreal innerW = qMax<qreal>(1.0, width - mLeft - mRight);
    const qreal innerH = qMax<qreal>(1.0, height - mTop - mBottom);

    auto parseAxis = [&](const QVariantMap &map, AxisSpec &axis, QString &err) -> bool {
        const QString type = map.value(QStringLiteral("type"), QStringLiteral("linear")).toString();
        if (type != QLatin1String("linear") && type != QLatin1String("log")) {
            err = QStringLiteral("axis type %1 unsupported").arg(type);
            return false;
        }
        axis.isLog = (type == QLatin1String("log"));
        axis.invert = map.value(QStringLiteral("invert")).toBool();
        axis.sticky = (map.value(QStringLiteral("position")).toString() == QLatin1String("sticky"));
        axis.label = map.value(QStringLiteral("label")).toString();
        if (map.contains(QStringLiteral("domain")) && map.value(QStringLiteral("domain")).typeId() == QMetaType::QVariantList) {
            const auto dom = map.value(QStringLiteral("domain")).toList();
            if (dom.size() >= 2 && isVariantNumber(dom.at(0)) && isVariantNumber(dom.at(1))) {
                const double a = dom.at(0).toDouble();
                const double b = dom.at(1).toDouble();
                if (std::isfinite(a) && std::isfinite(b) && a != b) {
                    axis.hasDomain = true;
                    axis.d0 = a;
                    axis.d1 = b;
                }
            }
        }
        return true;
    };

    AxisSpec xAxis;
    AxisSpec yAxis;
    if (!parseAxis(options.value(QStringLiteral("xAxis")).toMap(), xAxis, out.error)) return out;
    if (!parseAxis(options.value(QStringLiteral("yAxis")).toMap(), yAxis, out.error)) return out;

    double polarRMax = 0.0;
    bool hasPolarRadius = false;
    if (isPolarCoord) {
        const auto polarMap = options.value(QStringLiteral("polar")).toMap();
        const auto rDom = polarMap.value(QStringLiteral("radiusDomain")).toList();
        if (rDom.size() >= 2 && isVariantNumber(rDom.at(1))) {
            polarRMax = rDom.at(1).toDouble();
            hasPolarRadius = std::isfinite(polarRMax) && polarRMax > 0.0;
        }
    }

    double xMin = 0.0;
    double xMax = 0.0;
    if (xAxis.hasDomain) {
        xMin = xAxis.d0;
        xMax = xAxis.d1;
    } else if (xAxis.isLog) {
        xMin = 1.0;
        xMax = 10.0;
    } else if (hasPolarRadius) {
        xMin = -1.2 * polarRMax;
        xMax = 1.2 * polarRMax;
    } else {
        xMin = -6.0;
        xMax = 6.0;
    }

    double yMin = 0.0;
    double yMax = 0.0;
    if (yAxis.hasDomain) {
        yMin = yAxis.d0;
        yMax = yAxis.d1;
    } else if (yAxis.isLog) {
        yMin = 1.0;
        yMax = 10.0;
    } else if (hasPolarRadius) {
        yMin = -1.2 * polarRMax;
        yMax = 1.2 * polarRMax;
    } else {
        const double span = innerH * (xMax - xMin) / innerW;
        yMin = -span / 2.0;
        yMax = span / 2.0;
    }

    if (isPolarCoord) {
        const double xSpan = xMax - xMin;
        const double ySpan = yMax - yMin;
        const double aspect = innerW / innerH;
        if (xSpan / ySpan < aspect) {
            const double cx = 0.5 * (xMin + xMax);
            const double half = 0.5 * ySpan * aspect;
            xMin = cx - half;
            xMax = cx + half;
        } else {
            const double cy = 0.5 * (yMin + yMax);
            const double half = 0.5 * xSpan / aspect;
            yMin = cy - half;
            yMax = cy + half;
        }
    }

    if (overrideState && overrideState->initialized) {
        xMin = overrideState->xMin;
        xMax = overrideState->xMax;
        yMin = overrideState->yMin;
        yMax = overrideState->yMax;
    }

    out.plotArea = QRectF(mLeft, mTop, innerW, innerH);
    out.xLog = xAxis.isLog;
    out.yLog = yAxis.isLog;
    out.xInvert = xAxis.invert;
    out.yInvert = yAxis.invert;
    out.state.xMin = xMin;
    out.state.xMax = xMax;
    out.state.yMin = yMin;
    out.state.yMax = yMax;
    out.state.initialized = true;
    if (overrideState) {
        out.state.hasHover = overrideState->hasHover;
        out.state.hoverX = overrideState->hoverX;
        out.state.hoverY = overrideState->hoverY;
    }

    // Parse annotations.
    QList<AnnotationSpec> annotations;
    if (options.contains(QStringLiteral("annotations"))
        && options.value(QStringLiteral("annotations")).typeId() == QMetaType::QVariantList) {
        for (const auto &item : options.value(QStringLiteral("annotations")).toList()) {
            const auto map = item.toMap();
            AnnotationSpec ann;
            if (map.contains(QStringLiteral("x")) && isVariantNumber(map.value(QStringLiteral("x")))) {
                ann.hasX = true;
                ann.value = map.value(QStringLiteral("x")).toDouble();
            } else if (map.contains(QStringLiteral("y")) && isVariantNumber(map.value(QStringLiteral("y")))) {
                ann.hasX = false;
                ann.value = map.value(QStringLiteral("y")).toDouble();
            } else {
                continue;
            }
            ann.text = map.value(QStringLiteral("text")).toString();
            annotations.append(ann);
        }
    }

    // Parse tip options.
    const auto tipMap = options.value(QStringLiteral("tip")).toMap();
    const bool tipXLine = tipMap.value(QStringLiteral("xLine")).toBool();
    const bool tipYLine = tipMap.value(QStringLiteral("yLine")).toBool();

    // Parse data items.
    const auto dataList = options.value(QStringLiteral("data")).toList();
    QList<DatumSpec> data;
    data.reserve(dataList.size());
    for (qsizetype i = 0; i < dataList.size(); ++i) {
        const auto &rawItem = dataList.at(i);
        if (rawItem.typeId() != QMetaType::QVariantMap) {
            out.error = QStringLiteral("function-plot: invalid datum at index %1").arg(i);
            return out;
        }
        const auto map = rawItem.toMap();
        DatumSpec d;
        d.index = static_cast<int>(i);
        d.graphType = map.value(QStringLiteral("graphType"), QStringLiteral("interval")).toString();
        d.sampler = map.value(QStringLiteral("sampler"),
                              d.graphType == QLatin1String("interval") ? QStringLiteral("interval") : QStringLiteral("builtIn")).toString();
        d.fnType = map.value(QStringLiteral("fnType"), QStringLiteral("linear")).toString();
        d.title = map.value(QStringLiteral("title")).toString();
        d.closed = map.value(QStringLiteral("closed")).toBool();
        d.skipTip = map.value(QStringLiteral("skipTip")).toBool();
        d.attr = map.value(QStringLiteral("attr")).toMap();

        if (map.contains(QStringLiteral("color"))) {
            const QColor c(map.value(QStringLiteral("color")).toString());
            d.color = c.isValid() ? c : QColor(QLatin1String(kColors[static_cast<size_t>(i) % kColors.size()]));
        } else {
            d.color = QColor(QLatin1String(kColors[static_cast<size_t>(i) % kColors.size()]));
        }

        if (map.contains(QStringLiteral("scope")) && map.value(QStringLiteral("scope")).typeId() == QMetaType::QVariantMap) {
            const auto sc = map.value(QStringLiteral("scope")).toMap();
            for (auto it = sc.cbegin(); it != sc.cend(); ++it) {
                if (isVariantNumber(it.value())) d.scope.insert(it.key(), it.value().toDouble());
            }
        }

        if (map.contains(QStringLiteral("range")) && map.value(QStringLiteral("range")).typeId() == QMetaType::QVariantList) {
            const auto r = map.value(QStringLiteral("range")).toList();
            if (r.size() >= 2 && isVariantNumber(r.at(0)) && isVariantNumber(r.at(1))) {
                d.hasRange = true;
                d.r0 = r.at(0).toDouble();
                d.r1 = r.at(1).toDouble();
            }
        }
        if (map.contains(QStringLiteral("nSamples")) && isVariantNumber(map.value(QStringLiteral("nSamples")))) {
            d.nSamples = qBound(2, static_cast<int>(map.value(QStringLiteral("nSamples")).toDouble()), 10000);
        }

        if (d.graphType == QLatin1String("text")) {
            d.text = map.value(QStringLiteral("text")).toString();
            const auto loc = map.value(QStringLiteral("location")).toList();
            if (loc.size() >= 2 && isVariantNumber(loc.at(0)) && isVariantNumber(loc.at(1))) {
                d.location = QPointF(loc.at(0).toDouble(), loc.at(1).toDouble());
            }
            data.append(std::move(d));
            continue;
        }

        if (d.graphType != QLatin1String("interval")
            && d.graphType != QLatin1String("polyline")
            && d.graphType != QLatin1String("scatter")) {
            out.error = QStringLiteral("unsupported graphType: %1").arg(d.graphType);
            return out;
        }
        if (d.sampler != QLatin1String("interval") && d.sampler != QLatin1String("builtIn")) {
            out.error = QStringLiteral("Invalid sampler function %1").arg(d.sampler);
            return out;
        }

        if (d.fnType == QLatin1String("linear") || d.fnType == QLatin1String("implicit")) {
            if (!map.contains(QStringLiteral("fn")) || map.value(QStringLiteral("fn")).typeId() != QMetaType::QString) {
                out.error = QStringLiteral("expression must be a string");
                return out;
            }
            if (!compileExpr(map.value(QStringLiteral("fn")).toString(), d.fnExpr, out.error)) return out;
        } else if (d.fnType == QLatin1String("parametric")) {
            if (d.sampler == QLatin1String("interval")) {
                out.error = QStringLiteral("parametric is not supported in the `interval` sampler");
                return out;
            }
            if (!compileExpr(map.value(QStringLiteral("x")).toString(), d.xExpr, out.error)) return out;
            if (!compileExpr(map.value(QStringLiteral("y")).toString(), d.yExpr, out.error)) return out;
        } else if (d.fnType == QLatin1String("polar")) {
            if (d.sampler == QLatin1String("interval")) {
                out.error = QStringLiteral("polar is not supported in the `interval` sampler");
                return out;
            }
            if (!compileExpr(map.value(QStringLiteral("r")).toString(), d.rExpr, out.error)) return out;
        } else if (d.fnType == QLatin1String("points")) {
            if (d.sampler == QLatin1String("interval")) {
                out.error = QStringLiteral("points is not supported in the `interval` sampler");
                return out;
            }
            for (const auto &ptVar : map.value(QStringLiteral("points")).toList()) {
                const auto pair = ptVar.toList();
                if (pair.size() >= 2 && isVariantNumber(pair.at(0)) && isVariantNumber(pair.at(1))) {
                    d.points.append(QPointF(pair.at(0).toDouble(), pair.at(1).toDouble()));
                }
            }
        } else if (d.fnType == QLatin1String("vector")) {
            if (d.sampler == QLatin1String("interval")) {
                out.error = QStringLiteral("vector is not supported in the `interval` sampler");
                return out;
            }
            const auto vec = map.value(QStringLiteral("vector")).toList();
            if (vec.size() < 2 || !isVariantNumber(vec.at(0)) || !isVariantNumber(vec.at(1))) {
                out.error = QStringLiteral("function-plot: invalid vector");
                return out;
            }
            d.vector = QPointF(vec.at(0).toDouble(), vec.at(1).toDouble());
            const auto off = map.value(QStringLiteral("offset")).toList();
            if (off.size() >= 2 && isVariantNumber(off.at(0)) && isVariantNumber(off.at(1))) {
                d.offset = QPointF(off.at(0).toDouble(), off.at(1).toDouble());
            }
        } else {
            out.error = QStringLiteral("%1 is not supported").arg(d.fnType);
            return out;
        }

        if (map.contains(QStringLiteral("derivative"))
            && map.value(QStringLiteral("derivative")).typeId() == QMetaType::QVariantMap) {
            const auto derMap = map.value(QStringLiteral("derivative")).toMap();
            if (derMap.contains(QStringLiteral("fn")) && derMap.value(QStringLiteral("fn")).typeId() == QMetaType::QString) {
                if (!compileExpr(derMap.value(QStringLiteral("fn")).toString(), d.derivative.expr, out.error)) return out;
                d.derivative.present = true;
                if (derMap.contains(QStringLiteral("x0")) && isVariantNumber(derMap.value(QStringLiteral("x0")))) {
                    d.derivative.hasX0 = true;
                    d.derivative.x0 = derMap.value(QStringLiteral("x0")).toDouble();
                }
                d.derivative.updateOnMouseMove = derMap.value(QStringLiteral("updateOnMouseMove")).toBool();
            }
        }

        if (map.contains(QStringLiteral("secants"))
            && map.value(QStringLiteral("secants")).typeId() == QMetaType::QVariantList) {
            for (const auto &secVar : map.value(QStringLiteral("secants")).toList()) {
                const auto secMap = secVar.toMap();
                if (!secMap.contains(QStringLiteral("x0")) || !isVariantNumber(secMap.value(QStringLiteral("x0")))) {
                    out.error = QStringLiteral("secant must have the property `x0` defined");
                    return out;
                }
                SecantSpec s;
                s.x0 = secMap.value(QStringLiteral("x0")).toDouble();
                if (secMap.contains(QStringLiteral("x1")) && isVariantNumber(secMap.value(QStringLiteral("x1")))) {
                    s.hasX1 = true;
                    s.x1 = secMap.value(QStringLiteral("x1")).toDouble();
                }
                s.updateOnMouseMove = secMap.value(QStringLiteral("updateOnMouseMove")).toBool();
                d.secants.append(s);
            }
        }

        data.append(std::move(d));
    }

    // Scales (inside canvas coordinates [0, innerW] x [0, innerH]).
    const Scale xScale{xMin, xMax, xAxis.invert ? innerW : 0.0, xAxis.invert ? 0.0 : innerW, xAxis.isLog};
    const Scale yScale{yMin, yMax, yAxis.invert ? 0.0 : innerH, yAxis.invert ? innerH : 0.0, yAxis.isLog};

    // Resolve hover tip snap point (if interactive hover is active).
    int tipIndex = -1;
    double tipX = 0.0;
    double tipY = 0.0;
    if (overrideState && overrideState->hasHover) {
        double bestDist = std::numeric_limits<double>::infinity();
        for (const auto &d : data) {
            if (d.skipTip || d.fnType != QLatin1String("linear") || d.graphType == QLatin1String("text")) continue;
            const double lo = d.hasRange ? d.r0 : -kJsMaxSafeInt;
            const double hi = d.hasRange ? d.r1 : kJsMaxSafeInt;
            if (overrideState->hoverX > lo - 1.0 && overrideState->hoverX < hi + 1.0) {
                const double yVal = evalScalar(d.fnExpr, {overrideState->hoverX, 0.0, 0.0, 0.0, &d.scope});
                if (std::isfinite(yVal)) {
                    const double dist = std::fabs(yVal - overrideState->hoverY);
                    if (dist < bestDist) {
                        bestDist = dist;
                        tipIndex = d.index;
                    }
                }
            }
        }
        if (tipIndex >= 0) {
            const auto &d = data.at(tipIndex);
            tipX = overrideState->hoverX;
            if (d.hasRange) tipX = qBound(d.r0, tipX, d.r1);
            tipY = evalScalar(d.fnExpr, {tipX, 0.0, 0.0, 0.0, &d.scope});
            if (!std::isfinite(tipY)) tipIndex = -1;
        }
    }

    const QSize logical(qMax(1, qCeil(width * zoom)), qMax(1, qCeil(height * zoom)));
    const QSize pixels(qMax(1, qCeil(static_cast<qreal>(logical.width()) * scale)),
                       qMax(1, qCeil(static_cast<qreal>(logical.height()) * scale)));
    QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);

    const qreal sx = static_cast<qreal>(pixels.width()) / width;
    const qreal sy = static_cast<qreal>(pixels.height()) / height;
    const qreal rootFontSize = qBound(11.0, qMax(innerW, innerH) / 48.0, 14.0);

    QPainter painter(&image);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
    painter.scale(sx, sy);

    const QColor titleInk(QStringLiteral("#1e293b"));
    const QColor labelInk(QStringLiteral("#334155"));
    const QColor tickInk(QStringLiteral("#64748b"));
    const QColor axisColor(QStringLiteral("#94a3b8"));
    const QColor gridColor(QStringLiteral("#e2e8f0"));
    const QColor frameBorder(QStringLiteral("#cbd5e1"));

    // Rounded card background.
    painter.setPen(QPen(QColor(QStringLiteral("#e2e8f0")), 1.0));
    painter.setBrush(Qt::white);
    painter.drawRoundedRect(QRectF(0.5, 0.5, width - 1.0, height - 1.0), 12.0, 12.0);

    // Title.
    if (!title.isEmpty()) {
        const QFont titleFont = makeLabelFont(20.0, true);
        const QFontMetricsF tm(titleFont);
        painter.setFont(titleFont);
        painter.setPen(titleInk);
        const qreal tw = tm.horizontalAdvance(title);
        const qreal ty = (isPolarCoord ? 20.0 : mTop / 2.0) + (tm.ascent() - tm.descent()) / 2.0;
        painter.drawText(QPointF(mLeft + (innerW - tw) / 2.0, ty), title);
    }

    // Translate into canvas coordinate frame.
    painter.save();
    painter.translate(mLeft, mTop);

    // Subtle tinted plot area surface.
    if (!isPolarCoord) {
        painter.save();
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(QStringLiteral("#fafbfd")));
        painter.drawRect(QRectF(0.0, 0.0, innerW, innerH));
        painter.restore();
    }

    // Axes & Grid (cartesian or polar).
    if (!isPolarCoord) {
        const QList<double> xTicks = xAxis.isLog ? d3LogTicks(xMin, xMax) : d3LinearTicks(xMin, xMax, 10);
        const QList<double> yTicks = yAxis.isLog ? d3LogTicks(yMin, yMax) : d3LinearTicks(yMin, yMax, 10);

        qreal xAxisY = innerH;
        if (xAxis.sticky && !yAxis.isLog) {
            const double mid = 0.5 * (yMax + yMin);
            xAxisY = qBound(0.0, innerH / (yMax - yMin) * mid + innerH / 2.0, innerH);
        }
        qreal yAxisX = 0.0;
        if (yAxis.sticky && !xAxis.isLog) {
            const double mid = 0.5 * (xMax + xMin);
            yAxisX = qBound(0.0, innerW / (xMin - xMax) * mid + innerW / 2.0, innerW);
        }

        if (grid) {
            QPen gridPen(gridColor, 1.0, Qt::DashLine, Qt::RoundCap);
            gridPen.setDashPattern({3.5, 3.5});
            painter.setPen(gridPen);
            painter.setBrush(Qt::NoBrush);
            for (double tx : xTicks) {
                const qreal px = xScale.map(tx);
                if (px > 0.5 && px < innerW - 0.5) painter.drawLine(QPointF(px, 0.0), QPointF(px, innerH));
            }
            for (double ty : yTicks) {
                const qreal py = yScale.map(ty);
                if (py > 0.5 && py < innerH - 0.5) painter.drawLine(QPointF(0.0, py), QPointF(innerW, py));
            }
        }

        // Clean plot frame + axis lines.
        painter.setPen(QPen(frameBorder, 1.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(QRectF(0.0, 0.0, innerW, innerH));
        painter.setPen(QPen(axisColor, 1.2));
        painter.drawLine(QPointF(0.0, xAxisY), QPointF(innerW, xAxisY));
        painter.drawLine(QPointF(yAxisX, 0.0), QPointF(yAxisX, innerH));

        // Tick marks & crisp sans-serif tick labels.
        const QFont tickFont = makeSansFont(10.5);
        const QFontMetricsF tickFm(tickFont);
        painter.setFont(tickFont);
        for (double tx : xTicks) {
            const qreal px = xScale.map(tx);
            if (px < -0.5 || px > innerW + 0.5) continue;
            painter.setPen(QPen(axisColor, 1.0));
            painter.drawLine(QPointF(px, xAxisY), QPointF(px, xAxisY + 4.0));
            const QString lbl = formatTick(tx);
            painter.setPen(tickInk);
            painter.drawText(QPointF(px - tickFm.horizontalAdvance(lbl) / 2.0, xAxisY + 15.0), lbl);
        }
        for (double ty : yTicks) {
            const qreal py = yScale.map(ty);
            if (py < -0.5 || py > innerH + 0.5) continue;
            painter.setPen(QPen(axisColor, 1.0));
            painter.drawLine(QPointF(yAxisX - 4.0, py), QPointF(yAxisX, py));
            const QString lbl = formatTick(ty);
            painter.setPen(tickInk);
            painter.drawText(QPointF(yAxisX - 7.0 - tickFm.horizontalAdvance(lbl), py + (tickFm.ascent() - tickFm.descent()) / 2.0), lbl);
        }

        // Axis labels.
        const QFont labelFont = makeLabelFont(rootFontSize, true);
        const QFontMetricsF labelFm(labelFont);
        painter.setFont(labelFont);
        painter.setPen(labelInk);
        if (!xAxis.label.isEmpty()) {
            painter.drawText(QPointF(innerW - labelFm.horizontalAdvance(xAxis.label) - 6.0, innerH - 8.0), xAxis.label);
        }
        if (!yAxis.label.isEmpty()) {
            painter.save();
            painter.rotate(-90.0);
            painter.drawText(QPointF(-labelFm.horizontalAdvance(yAxis.label) - 6.0, 8.0 + labelFm.ascent()), yAxis.label);
            painter.restore();
        }
    } else {
        // Polar grid (concentric circles & radial rays).
        const QPointF origin(xScale.map(0.0), yScale.map(0.0));
        const double pxPerUnit = std::fabs(xScale.map(1.0) - xScale.map(0.0));
        const double maxR = hasPolarRadius ? polarRMax : std::hypot(std::max(std::fabs(xMin), std::fabs(xMax)),
                                                                    std::max(std::fabs(yMin), std::fabs(yMax)));
        const auto radii = d3LinearTicks(0.0, maxR, 5);
        QPen circlePen(frameBorder, 1.0, Qt::DashLine);
        circlePen.setDashPattern({3.5, 3.5});
        painter.setPen(circlePen);
        painter.setBrush(Qt::NoBrush);
        for (double r : radii) {
            if (r <= 0.0) continue;
            const qreal pr = r * pxPerUnit;
            painter.drawEllipse(origin, pr, pr);
        }
        painter.setPen(QPen(gridColor, 1.0));
        for (int k = 0; k < 12; ++k) {
            const double ang = kTwoPi * static_cast<double>(k) / 12.0;
            const double rPx = maxR * pxPerUnit;
            painter.drawLine(origin, origin + QPointF(rPx * std::cos(ang), -rPx * std::sin(ang)));
        }
    }

    // Clip to plot content area.
    painter.save();
    painter.setClipRect(QRectF(0.0, 0.0, innerW, innerH));

    // Origin axes (x=0, y=0).
    if (!isPolarCoord) {
        painter.setPen(QPen(axisColor, 1.25));
        if (!xAxis.isLog && std::min(xMin, xMax) <= 0.0 && std::max(xMin, xMax) >= 0.0) {
            const qreal ox = xScale.map(0.0);
            painter.drawLine(QPointF(ox, 0.0), QPointF(ox, innerH));
        }
        if (!yAxis.isLog && std::min(yMin, yMax) <= 0.0 && std::max(yMin, yMax) >= 0.0) {
            const qreal oy = yScale.map(0.0);
            painter.drawLine(QPointF(0.0, oy), QPointF(innerW, oy));
        }
    }

    // Annotations.
    if (!annotations.isEmpty()) {
        const QFont annFont = makeLabelFont(rootFontSize - 1.0);
        const QFontMetricsF annFm(annFont);
        painter.setFont(annFont);
        QPen annPen(QColor(QStringLiteral("#94a3b8")), 1.15, Qt::DashLine, Qt::RoundCap);
        annPen.setDashPattern({4.0, 3.5});
        for (const auto &ann : annotations) {
            painter.setPen(annPen);
            if (ann.hasX) {
                const qreal ax = xScale.map(ann.value);
                painter.drawLine(QPointF(ax, 0.0), QPointF(ax, innerH));
                if (!ann.text.isEmpty()) {
                    const qreal tw = annFm.horizontalAdvance(ann.text);
                    const QRectF pill(ax + 4.0, 6.0, tw + 10.0, annFm.height() + 4.0);
                    painter.save();
                    painter.setPen(QPen(frameBorder, 0.9));
                    painter.setBrush(QColor(255, 255, 255, 238));
                    painter.drawRoundedRect(pill, 5.0, 5.0);
                    painter.setPen(labelInk);
                    painter.drawText(QPointF(pill.left() + 5.0, pill.center().y() + (annFm.ascent() - annFm.descent()) / 2.0), ann.text);
                    painter.restore();
                }
            } else {
                const qreal ay = yScale.map(ann.value);
                painter.drawLine(QPointF(0.0, ay), QPointF(innerW, ay));
                if (!ann.text.isEmpty()) {
                    const qreal tw = annFm.horizontalAdvance(ann.text);
                    const QRectF pill(6.0, ay - annFm.height() - 6.0, tw + 10.0, annFm.height() + 4.0);
                    painter.save();
                    painter.setPen(QPen(frameBorder, 0.9));
                    painter.setBrush(QColor(255, 255, 255, 238));
                    painter.drawRoundedRect(pill, 5.0, 5.0);
                    painter.setPen(labelInk);
                    painter.drawText(QPointF(pill.left() + 5.0, pill.center().y() + (annFm.ascent() - annFm.descent()) / 2.0), ann.text);
                    painter.restore();
                }
            }
        }
    }

    // Draw each data series.
    const int defaultSamples = qMin(5500, qMax(64, static_cast<int>(std::floor(innerW * 2.0 + 0.5))));
    for (const auto &d : data) {
        if (d.graphType == QLatin1String("text")) {
            QFont tf = makeLabelFont(rootFontSize);
            if (d.attr.contains(QStringLiteral("font-size"))) {
                bool ok = false;
                const double fs = d.attr.value(QStringLiteral("font-size")).toDouble(&ok);
                if (ok && fs > 0.0) tf.setPixelSize(qRound(fs));
            }
            QColor tc = d.color;
            if (d.attr.contains(QStringLiteral("fill"))) {
                const QColor c(d.attr.value(QStringLiteral("fill")).toString());
                if (c.isValid()) tc = c;
            }
            painter.setFont(tf);
            painter.setPen(tc);
            const qreal tx = xScale.map(d.location.x());
            const qreal ty = yScale.map(d.location.y());
            qreal dx = 0.0;
            const QString anchor = d.attr.value(QStringLiteral("text-anchor")).toString();
            if (anchor == QLatin1String("middle")) dx = -QFontMetricsF(tf).horizontalAdvance(d.text) / 2.0;
            else if (anchor == QLatin1String("end")) dx = -QFontMetricsF(tf).horizontalAdvance(d.text);
            painter.drawText(QPointF(tx + dx, ty), d.text);
            continue;
        }

        const double domLo = std::min(xMin, xMax);
        const double domHi = std::max(xMin, xMax);
        const double effLo = d.hasRange ? std::max(domLo, d.r0) : domLo;
        const double effHi = d.hasRange ? std::min(domHi, d.r1) : domHi;
        const int nSamples = d.nSamples > 0 ? d.nSamples : defaultSamples;

        if (d.graphType == QLatin1String("interval")) {
            if (d.fnType == QLatin1String("linear")) {
                if (effHi > effLo) {
                    const auto xs = sampleSpace(xAxis.isLog, effLo, effHi, nSamples);
                    struct Strip {
                        bool isHole = false;
                        Interval xIv;
                        Interval yIv;
                    };
                    QList<Strip> strips;
                    strips.reserve(xs.size());
                    for (qsizetype k = 0; k + 1 < xs.size(); ++k) {
                        const Interval xi = Interval::make(xs.at(k), xs.at(k + 1));
                        const Interval yi = evalInterval(d.fnExpr, xi, Interval::singleton(0.0), &d.scope);
                        if (yi.whole) strips.append({true, xi, yi});
                        else if (!yi.empty) strips.append({false, xi, yi});
                    }
                    // Stitch asymptotes across whole intervals (exact port of 8458).
                    const double yDomLo = std::min(yMin, yMax);
                    const double yDomHi = std::max(yMin, yMax);
                    for (qsizetype k = 1; k + 1 < strips.size(); ++k) {
                        if (!strips.at(k).isHole) continue;
                        auto &prev = strips[k - 1];
                        auto &next = strips[k + 1];
                        if (prev.isHole || next.isHole) continue;
                        const bool overlap = !(prev.yIv.hi < next.yIv.lo || next.yIv.hi < prev.yIv.lo);
                        if (!overlap) {
                            if (prev.yIv.lo > next.yIv.hi) {
                                prev.yIv.hi = std::max(yDomHi, prev.yIv.hi);
                                next.yIv.lo = std::min(yDomLo, next.yIv.lo);
                            } else if (prev.yIv.hi < next.yIv.lo) {
                                prev.yIv.lo = std::min(yDomLo, prev.yIv.lo);
                                next.yIv.hi = std::max(yDomHi, next.yIv.hi);
                            }
                        }
                    }
                    const qreal scaledDx = xs.size() >= 2 ? std::fabs(xScale.map(xs.at(1)) - xScale.map(xs.at(0))) : 1.0;
                    const qreal strokeW = qMax<qreal>(scaledDx, 2.0);
                    QPen pen(d.color, strokeW, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
                    qreal opacity = 1.0;
                    applyPenAttr(pen, opacity, d.attr);
                    painter.save();
                    const double rMin = std::min(yScale.r0, yScale.r1);
                    const double rMax = std::max(yScale.r0, yScale.r1);
                    if (d.closed) {
                        painter.save();
                        painter.setRenderHint(QPainter::Antialiasing, false);
                        painter.setPen(Qt::NoPen);
                        QColor fillCol = pen.color();
                        fillCol.setAlphaF(static_cast<float>(0.22 * opacity));
                        painter.setBrush(fillCol);
                        for (const auto &s : strips) {
                            if (s.isHole) continue;
                            const double lo = std::min(s.yIv.lo, 0.0);
                            const double hi = std::max(s.yIv.hi, 0.0);
                            double p1 = std::isfinite(hi) ? yScale.map(hi) : (yAxis.invert ? rMax : rMin);
                            double p2 = std::isfinite(lo) ? yScale.map(lo) : (yAxis.invert ? rMin : rMax);
                            if (p1 > p2) std::swap(p1, p2);
                            const double top = std::max(rMin, p1);
                            const double bot = std::min(rMax, p2);
                            if (top > bot) continue;
                            double x1 = xScale.map(s.xIv.lo);
                            double x2 = xScale.map(s.xIv.hi);
                            if (x1 > x2) std::swap(x1, x2);
                            painter.drawRect(QRectF(x1, top, x2 - x1, std::max(bot - top, 1.0)));
                        }
                        painter.restore();
                    }
                    painter.setOpacity(opacity);
                    painter.setPen(pen);
                    painter.setBrush(Qt::NoBrush);
                    QPainterPath intervalPath;
                    for (const auto &s : strips) {
                        if (s.isHole) continue;
                        double p1 = std::isfinite(s.yIv.hi) ? yScale.map(s.yIv.hi) : (yAxis.invert ? rMax : rMin);
                        double p2 = std::isfinite(s.yIv.lo) ? yScale.map(s.yIv.lo) : (yAxis.invert ? rMin : rMax);
                        if (p1 > p2) std::swap(p1, p2);
                        const double top = std::max(rMin, p1);
                        const double bot = std::min(rMax, p2);
                        if (top > bot) continue;
                        const double cx = 0.5 * (xScale.map(s.xIv.lo) + xScale.map(s.xIv.hi));
                        intervalPath.moveTo(cx, top);
                        intervalPath.lineTo(cx, std::max(bot, top + 0.5));
                    }
                    painter.drawPath(intervalPath);
                    painter.restore();
                }
            } else if (d.fnType == QLatin1String("implicit")) {
                // Iterative quadtree interval subdivision (non-recursive port of 8458:p).
                const double pixelDx = std::fabs(xScale.invert(1.0) - xScale.invert(0.0));
                const double pixelDy = std::fabs(yScale.invert(1.0) - yScale.invert(0.0));
                QList<QPair<Interval, Interval>> work;
                work.reserve(1024);
                work.append({Interval::make(domLo, domHi), Interval::make(std::min(yMin, yMax), std::max(yMin, yMax))});
                QPen pen(d.color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
                qreal opacity = 1.0;
                applyPenAttr(pen, opacity, d.attr);
                painter.save();
                painter.setOpacity(opacity);
                painter.setPen(pen);
                int iters = 0;
                constexpr int kMaxQuadIters = 200000;
                while (!work.isEmpty() && iters < kMaxQuadIters) {
                    ++iters;
                    const auto box = work.takeLast();
                    const Interval res = evalInterval(d.fnExpr, box.first, box.second, &d.scope);
                    if (!res.zeroIn()) continue;
                    const double wx = box.first.hi - box.first.lo;
                    const double wy = box.second.hi - box.second.lo;
                    if (wx <= pixelDx && wy <= pixelDy) {
                        const double cx = xScale.map(box.first.lo) + 0.5;
                        double y1 = yScale.map(box.second.hi);
                        double y2 = yScale.map(box.second.lo);
                        if (y1 > y2) std::swap(y1, y2);
                        painter.drawLine(QPointF(cx, y1), QPointF(cx, std::max(y2, y1 + 0.5)));
                        continue;
                    }
                    const double mx = 0.5 * (box.first.lo + box.first.hi);
                    const double my = 0.5 * (box.second.lo + box.second.hi);
                    const Interval xL = Interval::make(box.first.lo, mx);
                    const Interval xR = Interval::make(mx, box.first.hi);
                    const Interval yB = Interval::make(box.second.lo, my);
                    const Interval yT = Interval::make(my, box.second.hi);
                    work.append({xL, yB});
                    work.append({xL, yT});
                    work.append({xR, yB});
                    work.append({xR, yT});
                }
                painter.restore();
            }
        } else {
            // Sample points for polyline or scatter.
            QList<QList<QPointF>> segments;
            if (d.fnType == QLatin1String("linear")) {
                if (effHi > effLo) {
                    segments = sampleBuiltInLinear(d, xAxis, effLo, effHi, nSamples, yScale);
                }
            } else if (d.fnType == QLatin1String("parametric")) {
                const double t0 = d.hasRange ? d.r0 : 0.0;
                const double t1 = d.hasRange ? d.r1 : kTwoPi;
                const auto ts = sampleSpace(false, t0, t1, nSamples);
                QList<QPointF> seg;
                seg.reserve(ts.size());
                for (double tv : ts) {
                    const double px = evalScalar(d.xExpr, {0.0, 0.0, tv, 0.0, &d.scope});
                    const double py = evalScalar(d.yExpr, {0.0, 0.0, tv, 0.0, &d.scope});
                    seg.append(QPointF(px, py));
                }
                segments.append(std::move(seg));
            } else if (d.fnType == QLatin1String("polar")) {
                const double a0 = d.hasRange ? d.r0 : -kPi;
                const double a1 = d.hasRange ? d.r1 : kPi;
                const auto thetas = sampleSpace(false, a0, a1, nSamples);
                QList<QPointF> seg;
                seg.reserve(thetas.size());
                for (double th : thetas) {
                    const double rv = evalScalar(d.rExpr, {0.0, 0.0, 0.0, th, &d.scope});
                    seg.append(QPointF(rv * std::cos(th), rv * std::sin(th)));
                }
                segments.append(std::move(seg));
            } else if (d.fnType == QLatin1String("points")) {
                if (!d.points.isEmpty()) segments.append(d.points);
            } else if (d.fnType == QLatin1String("vector")) {
                segments.append({d.offset, d.offset + d.vector});
            }

            if (d.graphType == QLatin1String("polyline")) {
                drawPolylineSegments(painter, segments, xScale, yScale, d.color, d.closed,
                                     false, d.fnType == QLatin1String("vector"), 1.0, d.attr);
            } else if (d.graphType == QLatin1String("scatter")) {
                qreal radius = 3.2;
                if (d.attr.contains(QStringLiteral("r"))) {
                    bool ok = false;
                    const double rv = d.attr.value(QStringLiteral("r")).toDouble(&ok);
                    if (ok && rv > 0.0) radius = rv;
                }
                QPen pen(Qt::white, 1.4);
                qreal opacity = 0.9;
                applyPenAttr(pen, opacity, d.attr);
                QColor fill = d.color;
                if (d.attr.contains(QStringLiteral("fill"))) {
                    const QColor fc(d.attr.value(QStringLiteral("fill")).toString());
                    if (fc.isValid()) fill = fc;
                }
                painter.save();
                painter.setOpacity(opacity);
                painter.setPen(pen);
                painter.setBrush(fill);
                for (const auto &seg : segments) {
                    for (const auto &pt : seg) {
                        const double px = xScale.map(pt.x());
                        const double py = yScale.map(pt.y());
                        if (std::isfinite(px) && std::isfinite(py)) {
                            painter.drawEllipse(QPointF(px, py), radius, radius);
                        }
                    }
                }
                painter.restore();
            }
        }

        // Derivative tangent line helper.
        if (d.derivative.present && d.fnType == QLatin1String("linear")) {
            bool activeX0 = d.derivative.hasX0;
            double x0 = d.derivative.x0;
            if (d.derivative.updateOnMouseMove && tipIndex >= 0) {
                activeX0 = true;
                x0 = tipX;
            }
            if (activeX0) {
                const double y0 = evalScalar(d.fnExpr, {x0, 0.0, 0.0, 0.0, &d.scope});
                const double m = evalScalar(d.derivative.expr, {x0, 0.0, 0.0, 0.0, &d.scope});
                if (std::isfinite(y0) && std::isfinite(m)) {
                    const QList<QPointF> line{{domLo, m * (domLo - x0) + y0}, {domHi, m * (domHi - x0) + y0}};
                    drawPolylineSegments(painter, {line}, xScale, yScale, d.color, false, true, false, 0.7, {}, 1.5, true);
                }
            }
        }

        // Secant lines helper.
        if (!d.secants.isEmpty() && d.fnType == QLatin1String("linear")) {
            for (const auto &sec : d.secants) {
                bool hasX1 = sec.hasX1;
                double x1 = sec.x1;
                if (sec.updateOnMouseMove && tipIndex >= 0) {
                    hasX1 = true;
                    x1 = tipX;
                }
                if (!hasX1 || sec.x0 == x1) continue;
                const double y0 = evalScalar(d.fnExpr, {sec.x0, 0.0, 0.0, 0.0, &d.scope});
                const double y1 = evalScalar(d.fnExpr, {x1, 0.0, 0.0, 0.0, &d.scope});
                if (std::isfinite(y0) && std::isfinite(y1)) {
                    const double m = (y1 - y0) / (x1 - sec.x0);
                    const QList<QPointF> line{{domLo, m * (domLo - sec.x0) + y0}, {domHi, m * (domHi - sec.x0) + y0}};
                    drawPolylineSegments(painter, {line}, xScale, yScale, d.color, false, true, false, 0.7, {}, 1.5, true);
                }
            }
        }
    }

    // Interactive hover tip (circle, dashed guidelines, pill tooltip).
    if (tipIndex >= 0) {
        const auto &d = data.at(tipIndex);
        const double cx = qBound(-20.0, xScale.map(tipX), innerW + 20.0);
        const double cy = qBound(-20.0, yScale.map(tipY), innerH + 20.0);
        QPen guidePen(QColor(QStringLiteral("#94a3b8")), 1.0, Qt::CustomDashLine, Qt::RoundCap);
        guidePen.setDashPattern({4.0, 4.0});
        painter.save();
        painter.setPen(guidePen);
        if (tipXLine) painter.drawLine(QPointF(cx, 0.0), QPointF(cx, innerH));
        if (tipYLine) painter.drawLine(QPointF(0.0, cy), QPointF(innerW, cy));
        painter.restore();

        painter.setPen(QPen(Qt::white, 2.0));
        painter.setBrush(d.color);
        painter.drawEllipse(QPointF(cx, cy), 4.5, 4.5);

        const QFont tipFont = makeSansFont(11.0, true);
        const QFontMetricsF tipFm(tipFont);
        const QString coordText = QStringLiteral("(%1, %2)").arg(tipX, 0, 'f', 3).arg(tipY, 0, 'f', 3);
        const qreal tw = tipFm.horizontalAdvance(coordText);
        const qreal pillW = tw + 12.0;
        const qreal pillH = tipFm.height() + 6.0;
        const qreal px = (cx + 10.0 + pillW <= innerW - 4.0) ? (cx + 10.0) : qMax(4.0, cx - 10.0 - pillW);
        const qreal py = (cy - 10.0 - pillH >= 4.0) ? (cy - 10.0 - pillH) : qMin(innerH - pillH - 4.0, cy + 10.0);
        const QRectF pill(px, py, pillW, pillH);
        painter.save();
        painter.setPen(QPen(frameBorder, 1.0));
        painter.setBrush(QColor(255, 255, 255, 242));
        painter.drawRoundedRect(pill, 6.0, 6.0);
        painter.setFont(tipFont);
        painter.setPen(titleInk);
        painter.drawText(QPointF(pill.left() + 6.0, pill.center().y() + (tipFm.ascent() - tipFm.descent()) / 2.0), coordText);
        painter.restore();
    }

    painter.restore(); // unclip
    painter.restore(); // untranslate canvas

    // Top-right interactive legend pill.
    if (tipIndex >= 0) {
        const auto &d = data.at(tipIndex);
        QString legend = QStringLiteral("%1, %2").arg(tipX, 0, 'f', 3).arg(tipY, 0, 'f', 3);
        if (!d.title.isEmpty()) legend = d.title + QLatin1Char(' ') + legend;
        const QFont legFont = makeSansFont(11.5, true);
        const QFontMetricsF legFm(legFont);
        const qreal lw = legFm.horizontalAdvance(legend);
        const qreal pillW = lw + 18.0;
        const qreal pillH = legFm.height() + 6.0;
        const qreal lx = mLeft + innerW - (isPolarCoord ? 8.0 : 0.0) - pillW;
        const qreal ly = isPolarCoord ? 8.0 : qMax(4.0, (mTop - pillH) / 2.0);
        const QRectF pill(lx, ly, pillW, pillH);
        painter.save();
        painter.setPen(QPen(frameBorder, 1.0));
        painter.setBrush(QColor(255, 255, 255, 240));
        painter.drawRoundedRect(pill, 6.0, 6.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(d.color);
        painter.drawEllipse(QPointF(pill.left() + 8.0, pill.center().y()), 3.5, 3.5);
        painter.setFont(legFont);
        painter.setPen(labelInk);
        painter.drawText(QPointF(pill.left() + 15.0, pill.center().y() + (legFm.ascent() - legFm.descent()) / 2.0), legend);
        painter.restore();
    }

    painter.end();

    if (encodePng) {
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        if (!image.save(&buffer, "PNG")) {
            out.error = QStringLiteral("Failed to encode function-plot PNG");
            return out;
        }
        out.png = png;
    }
    out.image = image;
    out.logicalSize = logical;
    out.naturalSize = QSizeF(width, height);
    return out;
}
