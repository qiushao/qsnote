#include "MathRenderer.h"

#include <QBuffer>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QSet>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <memory>

namespace {
constexpr int kMaxDepth = 48;

enum class MathStyle { Display, Text, Script, ScriptScript };
enum class FontVariant { Default, Roman, Italic, Bold, BoldItalic, Blackboard, Calligraphic, Fraktur, Script, Sans, Typewriter, TextMode };
enum class AtomClass { Ord, Op, Bin, Rel, Open, Close, Punct, Inner };

qreal styleScale(MathStyle style) {
    switch (style) {
    case MathStyle::Display:
    case MathStyle::Text: return 1.0;
    case MathStyle::Script: return 0.72;
    case MathStyle::ScriptScript: return 0.56;
    }
    return 1.0;
}

MathStyle scriptStyle(MathStyle s) {
    return (s == MathStyle::Display || s == MathStyle::Text) ? MathStyle::Script : MathStyle::ScriptScript;
}

MathStyle fracChildStyle(MathStyle s) {
    if (s == MathStyle::Display) return MathStyle::Text;
    if (s == MathStyle::Text) return MathStyle::Script;
    return MathStyle::ScriptScript;
}

struct FontFamilies {
    QString main = QStringLiteral("KaTeX_Main");
    QString math = QStringLiteral("KaTeX_Math");
    QString ams = QStringLiteral("KaTeX_AMS");
    QString cal = QStringLiteral("KaTeX_Caligraphic");
    QString frak = QStringLiteral("KaTeX_Fraktur");
    QString sans = QStringLiteral("KaTeX_SansSerif");
    QString script = QStringLiteral("KaTeX_Script");
    QString mono = QStringLiteral("KaTeX_Typewriter");
    QString size1 = QStringLiteral("KaTeX_Size1");
    QString size2 = QStringLiteral("KaTeX_Size2");
    QString size3 = QStringLiteral("KaTeX_Size3");
    QString size4 = QStringLiteral("KaTeX_Size4");
    bool loaded = false;
};

FontFamilies &fonts() {
    static FontFamilies state;
    if (!state.loaded) {
        state.loaded = true;
        static const char *const kFiles[] = {
            ":/fonts/katex/KaTeX_AMS-Regular.ttf",
            ":/fonts/katex/KaTeX_Caligraphic-Bold.ttf",
            ":/fonts/katex/KaTeX_Caligraphic-Regular.ttf",
            ":/fonts/katex/KaTeX_Fraktur-Bold.ttf",
            ":/fonts/katex/KaTeX_Fraktur-Regular.ttf",
            ":/fonts/katex/KaTeX_Main-Bold.ttf",
            ":/fonts/katex/KaTeX_Main-BoldItalic.ttf",
            ":/fonts/katex/KaTeX_Main-Italic.ttf",
            ":/fonts/katex/KaTeX_Main-Regular.ttf",
            ":/fonts/katex/KaTeX_Math-BoldItalic.ttf",
            ":/fonts/katex/KaTeX_Math-Italic.ttf",
            ":/fonts/katex/KaTeX_SansSerif-Bold.ttf",
            ":/fonts/katex/KaTeX_SansSerif-Italic.ttf",
            ":/fonts/katex/KaTeX_SansSerif-Regular.ttf",
            ":/fonts/katex/KaTeX_Script-Regular.ttf",
            ":/fonts/katex/KaTeX_Size1-Regular.ttf",
            ":/fonts/katex/KaTeX_Size2-Regular.ttf",
            ":/fonts/katex/KaTeX_Size3-Regular.ttf",
            ":/fonts/katex/KaTeX_Size4-Regular.ttf",
            ":/fonts/katex/KaTeX_Typewriter-Regular.ttf",
        };
        for (const auto *path : kFiles) {
            QFontDatabase::addApplicationFont(QString::fromLatin1(path));
        }
    }
    return state;
}

QFont makeFont(FontVariant variant, qreal pxSize, bool isVariable = false) {
    const auto &f = fonts();
    QFont font;
    QStringList families;
    switch (variant) {
    case FontVariant::Default:
        if (isVariable) {
            families = {f.math, f.main, QStringLiteral("serif")};
            font.setItalic(true);
        } else {
            families = {f.main, f.ams, QStringLiteral("serif")};
        }
        break;
    case FontVariant::Roman:
        families = {f.main, f.ams, QStringLiteral("serif")};
        break;
    case FontVariant::Italic:
        families = {f.main, f.math, QStringLiteral("serif")};
        font.setItalic(true);
        break;
    case FontVariant::Bold:
        families = {f.main, QStringLiteral("serif")};
        font.setWeight(QFont::Bold);
        break;
    case FontVariant::BoldItalic:
        families = {f.math, f.main, QStringLiteral("serif")};
        font.setWeight(QFont::Bold);
        font.setItalic(true);
        break;
    case FontVariant::Blackboard:
        families = {f.ams, f.main, QStringLiteral("serif")};
        break;
    case FontVariant::Calligraphic:
        families = {f.cal, f.main, QStringLiteral("serif")};
        break;
    case FontVariant::Fraktur:
        families = {f.frak, f.main, QStringLiteral("serif")};
        break;
    case FontVariant::Script:
        families = {f.script, f.cal, f.main, QStringLiteral("serif")};
        break;
    case FontVariant::Sans:
        families = {f.sans, QStringLiteral("sans-serif")};
        break;
    case FontVariant::Typewriter:
        families = {f.mono, QStringLiteral("monospace")};
        break;
    case FontVariant::TextMode:
        families = {f.main, QStringLiteral("Noto Sans CJK SC"), QStringLiteral("PingFang SC"), QStringLiteral("Microsoft YaHei"), QStringLiteral("sans-serif")};
        break;
    }
    font.setFamilies(families);
    font.setPixelSize(qMax(6, qRound(pxSize)));
    return font;
}

struct SymbolSpec {
    QString glyph;
    AtomClass cls = AtomClass::Ord;
    bool italic = false;
    bool bigOp = false;
    bool limitsInDisplay = false;
    bool useAms = false;
};

const QHash<QString, SymbolSpec> &symbolTable() {
    static const QHash<QString, SymbolSpec> table = {
        // Lowercase Greek (italic math)
        {"alpha", {"\u03b1", AtomClass::Ord, true}}, {"beta", {"\u03b2", AtomClass::Ord, true}},
        {"gamma", {"\u03b3", AtomClass::Ord, true}}, {"delta", {"\u03b4", AtomClass::Ord, true}},
        {"epsilon", {"\u03f5", AtomClass::Ord, true}}, {"varepsilon", {"\u03b5", AtomClass::Ord, true}},
        {"zeta", {"\u03b6", AtomClass::Ord, true}}, {"eta", {"\u03b7", AtomClass::Ord, true}},
        {"theta", {"\u03b8", AtomClass::Ord, true}}, {"vartheta", {"\u03d1", AtomClass::Ord, true}},
        {"iota", {"\u03b9", AtomClass::Ord, true}}, {"kappa", {"\u03ba", AtomClass::Ord, true}},
        {"lambda", {"\u03bb", AtomClass::Ord, true}}, {"mu", {"\u03bc", AtomClass::Ord, true}},
        {"nu", {"\u03bd", AtomClass::Ord, true}}, {"xi", {"\u03be", AtomClass::Ord, true}},
        {"omicron", {"\u03bf", AtomClass::Ord, true}}, {"pi", {"\u03c0", AtomClass::Ord, true}},
        {"varpi", {"\u03d6", AtomClass::Ord, true}}, {"rho", {"\u03c1", AtomClass::Ord, true}},
        {"varrho", {"\u03f1", AtomClass::Ord, true}}, {"sigma", {"\u03c3", AtomClass::Ord, true}},
        {"varsigma", {"\u03c2", AtomClass::Ord, true}}, {"tau", {"\u03c4", AtomClass::Ord, true}},
        {"upsilon", {"\u03c5", AtomClass::Ord, true}}, {"phi", {"\u03d5", AtomClass::Ord, true}},
        {"varphi", {"\u03c6", AtomClass::Ord, true}}, {"chi", {"\u03c7", AtomClass::Ord, true}},
        {"psi", {"\u03c8", AtomClass::Ord, true}}, {"omega", {"\u03c9", AtomClass::Ord, true}},
        // Uppercase Greek
        {"Gamma", {"\u0393"}}, {"Delta", {"\u0394"}}, {"Theta", {"\u0398"}}, {"Lambda", {"\u039b"}},
        {"Xi", {"\u039e"}}, {"Pi", {"\u03a0"}}, {"Sigma", {"\u03a3"}}, {"Upsilon", {"\u03a5"}},
        {"Phi", {"\u03a6"}}, {"Psi", {"\u03a8"}}, {"Omega", {"\u03a9"}},
        // Big operators
        {"sum", {"\u2211", AtomClass::Op, false, true, true}},
        {"prod", {"\u220f", AtomClass::Op, false, true, true}},
        {"coprod", {"\u2210", AtomClass::Op, false, true, true}},
        {"int", {"\u222b", AtomClass::Op, false, true, false}},
        {"iint", {"\u222c", AtomClass::Op, false, true, false}},
        {"iiint", {"\u222d", AtomClass::Op, false, true, false}},
        {"oint", {"\u222e", AtomClass::Op, false, true, false}},
        {"bigcup", {"\u22c3", AtomClass::Op, false, true, true}},
        {"bigcap", {"\u22c2", AtomClass::Op, false, true, true}},
        {"bigvee", {"\u22c1", AtomClass::Op, false, true, true}},
        {"bigwedge", {"\u22c0", AtomClass::Op, false, true, true}},
        {"bigoplus", {"\u2a01", AtomClass::Op, false, true, true}},
        {"bigotimes", {"\u2a02", AtomClass::Op, false, true, true}},
        {"bigodot", {"\u2a00", AtomClass::Op, false, true, true}},
        {"bigsqcup", {"\u2a06", AtomClass::Op, false, true, true}},
        {"biguplus", {"\u2a04", AtomClass::Op, false, true, true}},
        // Relations
        {"le", {"\u2264", AtomClass::Rel}}, {"leq", {"\u2264", AtomClass::Rel}}, {"leqslant", {"\u2a7d", AtomClass::Rel, false, false, false, true}},
        {"ge", {"\u2265", AtomClass::Rel}}, {"geq", {"\u2265", AtomClass::Rel}}, {"geqslant", {"\u2a7e", AtomClass::Rel, false, false, false, true}},
        {"ne", {"\u2260", AtomClass::Rel}}, {"neq", {"\u2260", AtomClass::Rel}},
        {"equiv", {"\u2261", AtomClass::Rel}}, {"approx", {"\u2248", AtomClass::Rel}},
        {"sim", {"\u223c", AtomClass::Rel}}, {"simeq", {"\u2243", AtomClass::Rel}},
        {"cong", {"\u2245", AtomClass::Rel}}, {"propto", {"\u221d", AtomClass::Rel}},
        {"ll", {"\u226a", AtomClass::Rel}}, {"gg", {"\u226b", AtomClass::Rel}},
        {"subset", {"\u2282", AtomClass::Rel}}, {"subseteq", {"\u2286", AtomClass::Rel}},
        {"supset", {"\u2283", AtomClass::Rel}}, {"supseteq", {"\u2287", AtomClass::Rel}},
        {"in", {"\u2208", AtomClass::Rel}}, {"notin", {"\u2209", AtomClass::Rel}},
        {"ni", {"\u220b", AtomClass::Rel}}, {"perp", {"\u22a5", AtomClass::Rel}},
        {"parallel", {"\u2225", AtomClass::Rel}}, {"mid", {"\u2223", AtomClass::Rel}},
        {"vdash", {"\u22a2", AtomClass::Rel}}, {"models", {"\u22a8", AtomClass::Rel}},
        {"prec", {"\u227a", AtomClass::Rel}}, {"succ", {"\u227b", AtomClass::Rel}},
        {"preceq", {"\u2aaf", AtomClass::Rel}}, {"succeq", {"\u2ab0", AtomClass::Rel}},
        {"colon", {":", AtomClass::Punct}}, {"triangleq", {"\u225c", AtomClass::Rel, false, false, false, true}},
        {"doteq", {"\u2250", AtomClass::Rel}},
        // Arrows
        {"to", {"\u2192", AtomClass::Rel}}, {"rightarrow", {"\u2192", AtomClass::Rel}},
        {"leftarrow", {"\u2190", AtomClass::Rel}}, {"gets", {"\u2190", AtomClass::Rel}},
        {"leftrightarrow", {"\u2194", AtomClass::Rel}},
        {"Rightarrow", {"\u21d2", AtomClass::Rel}}, {"Leftarrow", {"\u21d0", AtomClass::Rel}},
        {"Leftrightarrow", {"\u21d4", AtomClass::Rel}},
        {"implies", {"\u27f9", AtomClass::Rel}}, {"iff", {"\u27fa", AtomClass::Rel}},
        {"mapsto", {"\u21a6", AtomClass::Rel}}, {"longmapsto", {"\u27fc", AtomClass::Rel}},
        {"longrightarrow", {"\u27f6", AtomClass::Rel}}, {"longleftarrow", {"\u27f5", AtomClass::Rel}},
        {"longleftrightarrow", {"\u27f7", AtomClass::Rel}},
        {"uparrow", {"\u2191", AtomClass::Rel}}, {"downarrow", {"\u2193", AtomClass::Rel}},
        {"Uparrow", {"\u21d1", AtomClass::Rel}}, {"Downarrow", {"\u21d3", AtomClass::Rel}},
        {"nearrow", {"\u2197", AtomClass::Rel}}, {"searrow", {"\u2198", AtomClass::Rel}},
        {"nwarrow", {"\u2196", AtomClass::Rel}}, {"swarrow", {"\u2199", AtomClass::Rel}},
        // Binary operators
        {"pm", {"\u00b1", AtomClass::Bin}}, {"mp", {"\u2213", AtomClass::Bin}},
        {"times", {"\u00d7", AtomClass::Bin}}, {"div", {"\u00f7", AtomClass::Bin}},
        {"cdot", {"\u22c5", AtomClass::Bin}}, {"ast", {"\u2217", AtomClass::Bin}},
        {"star", {"\u22c6", AtomClass::Bin}}, {"circ", {"\u2218", AtomClass::Bin}},
        {"bullet", {"\u2219", AtomClass::Bin}}, {"oplus", {"\u2295", AtomClass::Bin}},
        {"ominus", {"\u2296", AtomClass::Bin}}, {"otimes", {"\u2297", AtomClass::Bin}},
        {"odot", {"\u2299", AtomClass::Bin}}, {"cup", {"\u222a", AtomClass::Bin}},
        {"cap", {"\u2229", AtomClass::Bin}}, {"setminus", {"\u2216", AtomClass::Bin}},
        {"wedge", {"\u2227", AtomClass::Bin}}, {"land", {"\u2227", AtomClass::Bin}},
        {"vee", {"\u2228", AtomClass::Bin}}, {"lor", {"\u2228", AtomClass::Bin}},
        {"dagger", {"\u2020", AtomClass::Bin}}, {"ddagger", {"\u2021", AtomClass::Bin}},
        {"triangleleft", {"\u25c3", AtomClass::Bin}}, {"triangleright", {"\u25b9", AtomClass::Bin}},
        {"uplus", {"\u228e", AtomClass::Bin}}, {"sqcup", {"\u2294", AtomClass::Bin}},
        {"sqcap", {"\u2293", AtomClass::Bin}},
        // Misc symbols & dots
        {"infty", {"\u221e"}}, {"partial", {"\u2202"}}, {"nabla", {"\u2207"}},
        {"forall", {"\u2200"}}, {"exists", {"\u2203"}}, {"nexists", {"\u2204", AtomClass::Ord, false, false, false, true}},
        {"emptyset", {"\u2205"}}, {"varnothing", {"\u2300", AtomClass::Ord, false, false, false, true}},
        {"neg", {"\u00ac"}}, {"lnot", {"\u00ac"}}, {"top", {"\u22a4"}}, {"bot", {"\u22a5"}},
        {"angle", {"\u2220"}}, {"triangle", {"\u25b3"}}, {"square", {"\u25a1"}},
        {"aleph", {"\u2135"}}, {"hbar", {"\u210f"}}, {"ell", {"\u2113", AtomClass::Ord, true}},
        {"Re", {"\u211c"}}, {"Im", {"\u2111"}}, {"wp", {"\u2118"}},
        {"prime", {"\u2032"}}, {"degree", {"\u00b0"}}, {"therefore", {"\u2234", AtomClass::Rel, false, false, false, true}},
        {"because", {"\u2235", AtomClass::Rel, false, false, false, true}},
        {"cdots", {"\u22ef", AtomClass::Inner}}, {"ldots", {"\u2026", AtomClass::Inner}},
        {"dots", {"\u2026", AtomClass::Inner}}, {"vdots", {"\u22ee", AtomClass::Ord}},
        {"ddots", {"\u22f1", AtomClass::Ord}}, {"checkmark", {"\u2713", AtomClass::Ord, false, false, false, true}},
        {"imath", {"\u0131", AtomClass::Ord, true}}, {"jmath", {"\u0237", AtomClass::Ord, true}},
        // Delimiters & escapes
        {"{", {"{", AtomClass::Open}}, {"}", {"}", AtomClass::Close}},
        {"lbrace", {"{", AtomClass::Open}}, {"rbrace", {"}", AtomClass::Close}},
        {"lvert", {"|", AtomClass::Open}}, {"rvert", {"|", AtomClass::Close}},
        {"vert", {"|", AtomClass::Ord}}, {"|", {"\u2225", AtomClass::Ord}},
        {"Vert", {"\u2225", AtomClass::Ord}}, {"lVert", {"\u2225", AtomClass::Open}},
        {"rVert", {"\u2225", AtomClass::Close}},
        {"langle", {"\u27e8", AtomClass::Open}}, {"rangle", {"\u27e9", AtomClass::Close}},
        {"lfloor", {"\u230a", AtomClass::Open}}, {"rfloor", {"\u230b", AtomClass::Close}},
        {"lceil", {"\u2308", AtomClass::Open}}, {"rceil", {"\u2309", AtomClass::Close}},
        {"backslash", {"\\", AtomClass::Ord}},
        {"$", {"$"}}, {"%", {"%"}}, {"_", {"_"}}, {"&", {"&"}}, {"#", {"#"}},
    };
    return table;
}

const QHash<QString, bool> &namedOperators() {
    // value == true means limits go above/below in display mode
    static const QHash<QString, bool> ops = {
        {"sin", false}, {"cos", false}, {"tan", false}, {"cot", false}, {"sec", false}, {"csc", false},
        {"arcsin", false}, {"arccos", false}, {"arctan", false},
        {"sinh", false}, {"cosh", false}, {"tanh", false}, {"coth", false},
        {"log", false}, {"ln", false}, {"lg", false}, {"exp", false},
        {"arg", false}, {"deg", false}, {"dim", false}, {"hom", false}, {"ker", false}, {"mod", false},
        {"lim", true}, {"limsup", true}, {"liminf", true},
        {"sup", true}, {"inf", true}, {"max", true}, {"min", true},
        {"det", true}, {"gcd", true}, {"Pr", true},
    };
    return ops;
}

QColor parseTexColor(const QString &name) {
    const auto trimmed = name.trimmed();
    if (trimmed.isEmpty()) return {};
    const QColor direct(trimmed);
    if (direct.isValid()) return direct;
    if (!trimmed.startsWith('#') && (trimmed.size() == 6 || trimmed.size() == 3)) {
        const QColor hex('#' + trimmed);
        if (hex.isValid()) return hex;
    }
    return {};
}

// ============================================================
// AST
// ============================================================
struct Node {
    enum class Kind {
        Row,
        Symbol,
        TextRun,
        Space,
        Frac,
        Sqrt,
        Scripts,
        Delimited,
        Matrix,
        Accent,
        Color,
        ColorBox,
        Font,
        StyleSwitch,
        Phantom,
        OverUnder
    };
    Kind kind = Kind::Row;
    AtomClass atomClass = AtomClass::Ord;
    QString text;
    QString aux; // right delim, accent cmd, env name, alignment spec, etc.
    QColor color;
    QColor bgColor;
    FontVariant font = FontVariant::Default;
    MathStyle style = MathStyle::Display;
    qreal spaceEm = 0.0;
    bool flag = false; // bigOp, hasRule, isVariable, italic, useAms, over(true)/under(false)
    bool limitsMode = false; // true = limits above/below in display
    bool forceLimits = false;
    bool forceNoLimits = false;
    QList<std::shared_ptr<Node>> children;
    QList<QList<std::shared_ptr<Node>>> rows;
};

using NodePtr = std::shared_ptr<Node>;

// ============================================================
// Tokenizer & Parser
// ============================================================
struct Token {
    enum class Type { End, Command, LBrace, RBrace, Caret, Underscore, Amp, NewLine, Char };
    Type type = Type::End;
    QString text;
    int srcStart = 0;
    int srcEnd = 0;
};

QList<Token> tokenize(const QString &src) {
    QList<Token> out;
    int i = 0;
    const int n = static_cast<int>(src.size());
    while (i < n) {
        const QChar ch = src.at(i);
        if (ch == '%') {
            while (i < n && src.at(i) != '\n') ++i;
            continue;
        }
        if (ch == '\\') {
            const int tokStart = i;
            ++i;
            if (i >= n) break;
            const QChar next = src.at(i);
            if (next == '\\') {
                ++i;
                // Skip optional [4pt] spacing after \\.
                if (i < n && src.at(i) == '[') {
                    int j = i + 1;
                    while (j < n && src.at(j) != ']') ++j;
                    if (j < n) i = j + 1;
                }
                out.append({Token::Type::NewLine, QStringLiteral("\\\\"), tokStart, i});
                continue;
            }
            if (next.isLetter()) {
                const int start = i;
                while (i < n && src.at(i).isLetter()) ++i;
                out.append({Token::Type::Command, src.mid(start, i - start), tokStart, i});
            } else {
                ++i;
                out.append({Token::Type::Command, QString(next), tokStart, i});
            }
            continue;
        }
        if (ch == '{') { out.append({Token::Type::LBrace, "{", i, i + 1}); ++i; continue; }
        if (ch == '}') { out.append({Token::Type::RBrace, "}", i, i + 1}); ++i; continue; }
        if (ch == '^') { out.append({Token::Type::Caret, "^", i, i + 1}); ++i; continue; }
        if (ch == '_') { out.append({Token::Type::Underscore, "_", i, i + 1}); ++i; continue; }
        if (ch == '&') { out.append({Token::Type::Amp, "&", i, i + 1}); ++i; continue; }
        if (ch == '~') { out.append({Token::Type::Command, " ", i, i + 1}); ++i; continue; }
        if (ch.isSpace()) { ++i; continue; }
        out.append({Token::Type::Char, QString(ch), i, i + 1});
        ++i;
    }
    out.append({Token::Type::End, {}, n, n});
    return out;
}

class Parser {
public:
    explicit Parser(const QString &src) : src_(src), tokens_(tokenize(src)) {}

    NodePtr parseDocument() { // NOLINT(misc-no-recursion)
        auto root = parseSequence(false, {}, 0);
        if (error_.isEmpty() && peek().type != Token::Type::End) {
            error_ = QStringLiteral("KaTeX parse error: Unexpected token '%1'").arg(peek().text);
        }
        return root;
    }

    [[nodiscard]] const QString &error() const { return error_; }

private:
    [[nodiscard]] const Token &peek(int offset = 0) const {
        const int idx = qMin(pos_ + offset, static_cast<int>(tokens_.size()) - 1);
        return tokens_.at(idx);
    }

    Token next() {
        const auto t = peek();
        if (pos_ + 1 < tokens_.size()) ++pos_;
        return t;
    }

    QString readBracedRawText() {
        if (peek().type != Token::Type::LBrace) {
            error_ = QStringLiteral("KaTeX parse error: Expected '{'");
            return {};
        }
        const int innerStart = next().srcEnd;
        int innerEnd = innerStart;
        int depth = 1;
        while (peek().type != Token::Type::End && depth > 0) {
            const auto t = next();
            if (t.type == Token::Type::LBrace) {
                ++depth;
            } else if (t.type == Token::Type::RBrace) {
                --depth;
                if (depth == 0) {
                    innerEnd = t.srcStart;
                    break;
                }
            }
            innerEnd = t.srcEnd;
        }
        if (depth > 0) {
            error_ = QStringLiteral("KaTeX parse error: Missing '}'");
            return {};
        }
        const QString raw = src_.mid(innerStart, innerEnd - innerStart);
        QString out;
        out.reserve(raw.size());
        for (int i = 0; i < raw.size(); ++i) {
            if (raw.at(i) == '\\' && i + 1 < raw.size()) {
                const QChar nxt = raw.at(i + 1);
                if (nxt == '%' || nxt == '$' || nxt == '_' || nxt == '&' || nxt == '#'
                    || nxt == '{' || nxt == '}' || nxt == ' ') {
                    out += nxt;
                    ++i;
                    continue;
                }
            } else if (raw.at(i) == '~') {
                out += ' ';
                continue;
            }
            out += raw.at(i);
        }
        return out;
    }

    QString readTextArg() {
        if (peek().type != Token::Type::LBrace) {
            const auto t = next();
            return t.text;
        }
        return readBracedRawText();
    }

    QString readDelimiter() {
        const auto t = next();
        if (t.type == Token::Type::Char) return t.text;
        if (t.type == Token::Type::Command) {
            if (t.text == "{" || t.text == "lbrace") return QStringLiteral("{");
            if (t.text == "}" || t.text == "rbrace") return QStringLiteral("}");
            if (t.text == "|" || t.text == "Vert" || t.text == "lVert" || t.text == "rVert") return QStringLiteral("\u2225");
            if (t.text == "vert" || t.text == "lvert" || t.text == "rvert") return QStringLiteral("|");
            if (t.text == "langle") return QStringLiteral("\u27e8");
            if (t.text == "rangle") return QStringLiteral("\u27e9");
            if (t.text == "lfloor") return QStringLiteral("\u230a");
            if (t.text == "rfloor") return QStringLiteral("\u230b");
            if (t.text == "lceil") return QStringLiteral("\u2308");
            if (t.text == "rceil") return QStringLiteral("\u2309");
            if (t.text == "backslash") return QStringLiteral("\\");
        }
        error_ = QStringLiteral("KaTeX parse error: Invalid delimiter '%1'").arg(t.text);
        return {};
    }

    NodePtr parseArgument(int depth) { // NOLINT(misc-no-recursion)
        if (depth > kMaxDepth) {
            error_ = QStringLiteral("KaTeX parse error: Maximum nesting depth exceeded");
            return std::make_shared<Node>();
        }
        if (peek().type == Token::Type::LBrace) {
            next();
            auto group = parseSequence(true, {}, depth + 1);
            if (peek().type == Token::Type::RBrace) next();
            else if (error_.isEmpty()) error_ = QStringLiteral("KaTeX parse error: Missing '}'");
            return group;
        }
        return parseAtom(depth + 1);
    }

    NodePtr parseSequence(bool stopAtRBrace, const QString &stopCmd, int depth) { // NOLINT(misc-no-recursion)
        auto row = std::make_shared<Node>();
        row->kind = Node::Kind::Row;
        if (depth > kMaxDepth) {
            error_ = QStringLiteral("KaTeX parse error: Maximum nesting depth exceeded");
            return row;
        }
        while (error_.isEmpty()) {
            const auto &t = peek();
            if (t.type == Token::Type::End) break;
            if (stopAtRBrace && t.type == Token::Type::RBrace) break;
            if (!stopCmd.isEmpty() && t.type == Token::Type::Command && t.text == stopCmd) break;
            if (stopCmd == "end" && (t.type == Token::Type::Amp || t.type == Token::Type::NewLine)) break;

            // Handle infix \over / \choose
            if (t.type == Token::Type::Command && (t.text == "over" || t.text == "choose")) {
                const bool isChoose = t.text == "choose";
                next();
                auto num = std::make_shared<Node>();
                num->kind = Node::Kind::Row;
                num->children = std::move(row->children);
                row->children.clear();
                auto den = parseSequence(stopAtRBrace, stopCmd, depth + 1);
                auto frac = std::make_shared<Node>();
                frac->kind = Node::Kind::Frac;
                frac->flag = !isChoose;
                frac->children = {num, den};
                if (isChoose) {
                    auto del = std::make_shared<Node>();
                    del->kind = Node::Kind::Delimited;
                    del->text = "(";
                    del->aux = ")";
                    del->children = {frac};
                    row->children.append(del);
                } else {
                    row->children.append(frac);
                }
                break;
            }

            // Scoped \color{c} rest...
            if (t.type == Token::Type::Command && t.text == "color") {
                next();
                const auto colStr = readBracedRawText();
                if (!error_.isEmpty()) break;
                const QColor col = parseTexColor(colStr);
                if (!col.isValid()) {
                    error_ = QStringLiteral("KaTeX parse error: Invalid color '%1'").arg(colStr);
                    break;
                }
                auto colNode = std::make_shared<Node>();
                colNode->kind = Node::Kind::Color;
                colNode->color = col;
                if (peek().type == Token::Type::LBrace) {
                    colNode->children.append(parseArgument(depth + 1));
                } else {
                    colNode->children.append(parseSequence(stopAtRBrace, stopCmd, depth + 1));
                }
                row->children.append(colNode);
                continue;
            }

            auto atom = parseAtomWithScripts(depth + 1);
            if (atom) row->children.append(atom);
        }
        return row;
    }

    NodePtr parseAtomWithScripts(int depth) { // NOLINT(misc-no-recursion)
        auto base = parseAtom(depth + 1);
        if (!base || !error_.isEmpty()) return base;

        bool forceLimits = false;
        bool forceNoLimits = false;
        while (peek().type == Token::Type::Command && (peek().text == "limits" || peek().text == "nolimits")) {
            if (next().text == "limits") { forceLimits = true; forceNoLimits = false; }
            else { forceNoLimits = true; forceLimits = false; }
        }

        NodePtr sub;
        NodePtr sup;
        // Handle trailing prime characters '
        int primes = 0;
        while (peek().type == Token::Type::Char && peek().text == "'") {
            next();
            ++primes;
        }
        if (primes > 0) {
            auto pNode = std::make_shared<Node>();
            pNode->kind = Node::Kind::Symbol;
            pNode->text = QString(primes, QChar(0x2032));
            sup = pNode;
        }

        while (peek().type == Token::Type::Underscore || peek().type == Token::Type::Caret) {
            const auto t = next();
            auto arg = parseArgument(depth + 1);
            if (t.type == Token::Type::Underscore) {
                sub = arg;
            } else {
                if (sup) {
                    auto combined = std::make_shared<Node>();
                    combined->kind = Node::Kind::Row;
                    combined->children = {sup, arg};
                    sup = combined;
                } else {
                    sup = arg;
                }
            }
        }
        if (!sub && !sup) return base;
        auto sc = std::make_shared<Node>();
        sc->kind = Node::Kind::Scripts;
        sc->atomClass = base->atomClass;
        sc->forceLimits = forceLimits;
        sc->forceNoLimits = forceNoLimits;
        sc->children = {base, sub, sup};
        return sc;
    }

    NodePtr parseAtom(int depth) { // NOLINT(misc-no-recursion)
        if (depth > kMaxDepth) {
            error_ = QStringLiteral("KaTeX parse error: Maximum nesting depth exceeded");
            return nullptr;
        }
        const auto t = next();
        if (t.type == Token::Type::End) return nullptr;
        if (t.type == Token::Type::LBrace) {
            auto group = parseSequence(true, {}, depth + 1);
            if (peek().type == Token::Type::RBrace) next();
            else if (error_.isEmpty()) error_ = QStringLiteral("KaTeX parse error: Missing '}'");
            return group;
        }
        if (t.type == Token::Type::RBrace) {
            error_ = QStringLiteral("KaTeX parse error: Unexpected '}'");
            return nullptr;
        }
        if (t.type == Token::Type::Caret || t.type == Token::Type::Underscore) {
            // Bare script with empty base
            auto empty = std::make_shared<Node>();
            empty->kind = Node::Kind::Row;
            --pos_;
            return empty;
        }
        if (t.type == Token::Type::Char) {
            auto sym = std::make_shared<Node>();
            sym->kind = Node::Kind::Symbol;
            const QChar ch = t.text.at(0);
            if (ch == '-') {
                sym->text = QStringLiteral("\u2212");
                sym->atomClass = AtomClass::Bin;
            } else if (ch == '+' || ch == '*') {
                sym->text = ch == '*' ? QStringLiteral("\u2217") : t.text;
                sym->atomClass = AtomClass::Bin;
            } else if (ch == '=' || ch == '<' || ch == '>') {
                sym->text = t.text;
                sym->atomClass = AtomClass::Rel;
            } else if (ch == '(' || ch == '[') {
                sym->text = t.text;
                sym->atomClass = AtomClass::Open;
            } else if (ch == ')' || ch == ']') {
                sym->text = t.text;
                sym->atomClass = AtomClass::Close;
            } else if (ch == ',' || ch == ';' || ch == ':') {
                sym->text = t.text;
                sym->atomClass = AtomClass::Punct;
            } else {
                sym->text = t.text;
                sym->atomClass = AtomClass::Ord;
                sym->flag = ch.isLetter() && ch.unicode() < 128; // Latin variable -> italic
            }
            return sym;
        }
        if (t.type != Token::Type::Command) {
            error_ = QStringLiteral("KaTeX parse error: Unexpected token '%1'").arg(t.text);
            return nullptr;
        }

        const auto &cmd = t.text;
        // Spacing commands
        if (cmd == "," || cmd == "thinspace") { auto n = std::make_shared<Node>(); n->kind = Node::Kind::Space; n->spaceEm = 0.167; return n; }
        if (cmd == ":" || cmd == "medspace") { auto n = std::make_shared<Node>(); n->kind = Node::Kind::Space; n->spaceEm = 0.222; return n; }
        if (cmd == ";" || cmd == "thickspace") { auto n = std::make_shared<Node>(); n->kind = Node::Kind::Space; n->spaceEm = 0.278; return n; }
        if (cmd == "!") { auto n = std::make_shared<Node>(); n->kind = Node::Kind::Space; n->spaceEm = -0.167; return n; }
        if (cmd == " ") { auto n = std::make_shared<Node>(); n->kind = Node::Kind::Space; n->spaceEm = 0.33; return n; }
        if (cmd == "enspace") { auto n = std::make_shared<Node>(); n->kind = Node::Kind::Space; n->spaceEm = 0.5; return n; }
        if (cmd == "quad") { auto n = std::make_shared<Node>(); n->kind = Node::Kind::Space; n->spaceEm = 1.0; return n; }
        if (cmd == "qquad") { auto n = std::make_shared<Node>(); n->kind = Node::Kind::Space; n->spaceEm = 2.0; return n; }
        if (cmd == "hspace" || cmd == "kern") {
            const auto arg = readBracedRawText().trimmed();
            auto n = std::make_shared<Node>();
            n->kind = Node::Kind::Space;
            double v = 0.5;
            if (arg.endsWith("em")) v = arg.chopped(2).toDouble();
            else if (arg.endsWith("pt")) v = arg.chopped(2).toDouble() / 12.0;
            else if (arg.endsWith("px")) v = arg.chopped(2).toDouble() / 16.0;
            n->spaceEm = v;
            return n;
        }

        // Fractions & binomials
        if (cmd == "frac" || cmd == "dfrac" || cmd == "tfrac" || cmd == "cfrac" || cmd == "binom" || cmd == "dbinom" || cmd == "tbinom") {
            auto num = parseArgument(depth + 1);
            auto den = parseArgument(depth + 1);
            auto frac = std::make_shared<Node>();
            frac->kind = Node::Kind::Frac;
            frac->flag = !(cmd == "binom" || cmd == "dbinom" || cmd == "tbinom");
            if (cmd == "dfrac" || cmd == "cfrac" || cmd == "dbinom") frac->aux = QStringLiteral("d");
            else if (cmd == "tfrac" || cmd == "tbinom") frac->aux = QStringLiteral("t");
            frac->children = {num, den};
            if (!frac->flag) {
                auto del = std::make_shared<Node>();
                del->kind = Node::Kind::Delimited;
                del->text = "(";
                del->aux = ")";
                del->children = {frac};
                return del;
            }
            return frac;
        }

        // Radicals
        if (cmd == "sqrt") {
            NodePtr indexNode;
            if (peek().type == Token::Type::Char && peek().text == "[") {
                next();
                auto idxRow = std::make_shared<Node>();
                idxRow->kind = Node::Kind::Row;
                while (error_.isEmpty() && peek().type != Token::Type::End
                       && !(peek().type == Token::Type::Char && peek().text == "]")) {
                    auto a = parseAtomWithScripts(depth + 1);
                    if (a) idxRow->children.append(a);
                }
                if (peek().type == Token::Type::Char && peek().text == "]") next();
                else if (error_.isEmpty()) error_ = QStringLiteral("KaTeX parse error: Missing ']' in \\sqrt");
                indexNode = idxRow;
            }
            auto body = parseArgument(depth + 1);
            auto sq = std::make_shared<Node>();
            sq->kind = Node::Kind::Sqrt;
            sq->children = {body, indexNode};
            return sq;
        }

        // Left / Right delimiters
        if (cmd == "left") {
            const auto leftDelim = readDelimiter();
            if (!error_.isEmpty()) return nullptr;
            auto body = parseSequence(false, QStringLiteral("right"), depth + 1);
            if (peek().type == Token::Type::Command && peek().text == "right") {
                next();
            } else {
                error_ = QStringLiteral("KaTeX parse error: Missing \\right");
                return nullptr;
            }
            const auto rightDelim = readDelimiter();
            auto del = std::make_shared<Node>();
            del->kind = Node::Kind::Delimited;
            del->text = leftDelim;
            del->aux = rightDelim;
            del->children = {body};
            return del;
        }
        if (cmd == "big" || cmd == "bigl" || cmd == "bigr" || cmd == "bigm"
            || cmd == "Big" || cmd == "Bigl" || cmd == "Bigr" || cmd == "Bigm"
            || cmd == "bigg" || cmd == "biggl" || cmd == "biggr" || cmd == "biggm"
            || cmd == "Bigg" || cmd == "Biggl" || cmd == "Biggr" || cmd == "Biggm") {
            const auto delim = readDelimiter();
            auto sym = std::make_shared<Node>();
            sym->kind = Node::Kind::Symbol;
            sym->text = delim;
            sym->spaceEm = cmd.startsWith("Bigg") ? 2.1 : (cmd.startsWith("bigg") ? 1.8 : (cmd.startsWith("Big") ? 1.45 : 1.15));
            return sym;
        }

        // Environments
        if (cmd == "begin") {
            const auto env = readBracedRawText().trimmed();
            if (!error_.isEmpty()) return nullptr;
            QString colSpec;
            if (env == "array") {
                colSpec = readBracedRawText().trimmed();
                if (!error_.isEmpty()) return nullptr;
            }
            auto mat = std::make_shared<Node>();
            mat->kind = Node::Kind::Matrix;
            mat->aux = env;
            mat->text = colSpec;
            QList<NodePtr> curRow;
            while (error_.isEmpty()) {
                auto cell = parseSequence(false, QStringLiteral("end"), depth + 1);
                curRow.append(cell);
                if (peek().type == Token::Type::Amp) {
                    next();
                    continue;
                }
                if (peek().type == Token::Type::NewLine) {
                    next();
                    mat->rows.append(curRow);
                    curRow.clear();
                    continue;
                }
                if (peek().type == Token::Type::Command && peek().text == "end") {
                    next();
                    const auto endEnv = readBracedRawText().trimmed();
                    if (endEnv != env) {
                        error_ = QStringLiteral("KaTeX parse error: Mismatched \\begin{%1} and \\end{%2}").arg(env, endEnv);
                        return nullptr;
                    }
                    if (!curRow.isEmpty() && !(curRow.size() == 1 && curRow.constFirst()->children.isEmpty() && !mat->rows.isEmpty())) {
                        mat->rows.append(curRow);
                    }
                    break;
                }
                error_ = QStringLiteral("KaTeX parse error: Missing \\end{%1}").arg(env);
                return nullptr;
            }
            static const QHash<QString, QPair<QString, QString>> envDelims = {
                {"pmatrix", {"(", ")"}}, {"bmatrix", {"[", "]"}}, {"Bmatrix", {"{", "}"}},
                {"vmatrix", {"|", "|"}}, {"Vmatrix", {"\u2225", "\u2225"}},
                {"cases", {"{", "."}}, {"dcases", {"{", "."}}, {"rcases", {".", "}"}},
            };
            const auto it = envDelims.constFind(env);
            if (it != envDelims.cend()) {
                auto del = std::make_shared<Node>();
                del->kind = Node::Kind::Delimited;
                del->text = it->first;
                del->aux = it->second;
                del->children = {mat};
                return del;
            }
            return mat;
        }

        // Fonts & Text
        if (cmd == "text" || cmd == "textrm" || cmd == "textbf" || cmd == "textit" || cmd == "texttt" || cmd == "textsf" || cmd == "operatorname") {
            const auto content = readTextArg();
            auto tr = std::make_shared<Node>();
            tr->kind = Node::Kind::TextRun;
            tr->text = content;
            tr->atomClass = cmd == "operatorname" ? AtomClass::Op : AtomClass::Ord;
            if (cmd == "textbf") tr->font = FontVariant::Bold;
            else if (cmd == "textit") tr->font = FontVariant::Italic;
            else if (cmd == "texttt") tr->font = FontVariant::Typewriter;
            else if (cmd == "textsf") tr->font = FontVariant::Sans;
            else if (cmd == "operatorname") tr->font = FontVariant::Roman;
            else tr->font = FontVariant::TextMode;
            return tr;
        }
        static const QHash<QString, FontVariant> fontCmds = {
            {"mathrm", FontVariant::Roman}, {"rm", FontVariant::Roman},
            {"mathit", FontVariant::Italic}, {"it", FontVariant::Italic},
            {"mathbf", FontVariant::Bold}, {"bf", FontVariant::Bold},
            {"boldsymbol", FontVariant::BoldItalic}, {"bm", FontVariant::BoldItalic},
            {"mathbb", FontVariant::Blackboard}, {"Bbb", FontVariant::Blackboard},
            {"mathcal", FontVariant::Calligraphic}, {"cal", FontVariant::Calligraphic},
            {"mathfrak", FontVariant::Fraktur}, {"frak", FontVariant::Fraktur},
            {"mathscr", FontVariant::Script},
            {"mathsf", FontVariant::Sans}, {"sf", FontVariant::Sans},
            {"mathtt", FontVariant::Typewriter}, {"tt", FontVariant::Typewriter},
        };
        if (fontCmds.contains(cmd)) {
            auto fn = std::make_shared<Node>();
            fn->kind = Node::Kind::Font;
            fn->font = fontCmds.value(cmd);
            fn->children.append(parseArgument(depth + 1));
            return fn;
        }

        // Style switches
        if (cmd == "displaystyle" || cmd == "textstyle" || cmd == "scriptstyle" || cmd == "scriptscriptstyle") {
            auto st = std::make_shared<Node>();
            st->kind = Node::Kind::StyleSwitch;
            st->style = cmd == "displaystyle" ? MathStyle::Display
                : (cmd == "textstyle" ? MathStyle::Text : (cmd == "scriptstyle" ? MathStyle::Script : MathStyle::ScriptScript));
            return st;
        }

        // Color & Boxes
        if (cmd == "textcolor") {
            const auto colStr = readBracedRawText();
            const QColor col = parseTexColor(colStr);
            if (!col.isValid()) {
                error_ = QStringLiteral("KaTeX parse error: Invalid color '%1'").arg(colStr);
                return nullptr;
            }
            auto body = parseArgument(depth + 1);
            auto n = std::make_shared<Node>();
            n->kind = Node::Kind::Color;
            n->color = col;
            n->children = {body};
            return n;
        }
        if (cmd == "colorbox" || cmd == "fcolorbox" || cmd == "boxed") {
            QColor border;
            QColor bg;
            if (cmd == "fcolorbox") {
                border = parseTexColor(readBracedRawText());
                bg = parseTexColor(readBracedRawText());
            } else if (cmd == "colorbox") {
                bg = parseTexColor(readBracedRawText());
            }
            NodePtr body;
            if (cmd == "colorbox" || cmd == "fcolorbox") {
                // Inside \colorbox, KaTeX switches to text mode, often containing $...$
                const auto raw = readBracedRawText();
                const auto trimmed = raw.trimmed();
                if (trimmed.size() >= 2 && trimmed.startsWith('$') && trimmed.endsWith('$')) {
                    Parser inner(trimmed.mid(1, trimmed.size() - 2));
                    body = inner.parseDocument();
                    if (!inner.error().isEmpty()) error_ = inner.error();
                } else {
                    auto tr = std::make_shared<Node>();
                    tr->kind = Node::Kind::TextRun;
                    tr->font = FontVariant::TextMode;
                    tr->text = raw;
                    body = tr;
                }
            } else {
                body = parseArgument(depth + 1);
            }
            auto box = std::make_shared<Node>();
            box->kind = Node::Kind::ColorBox;
            box->bgColor = bg;
            box->color = border;
            box->flag = (cmd == "boxed" || cmd == "fcolorbox");
            box->children = {body};
            return box;
        }

        // Phantom
        if (cmd == "phantom" || cmd == "hphantom" || cmd == "vphantom") {
            auto ph = std::make_shared<Node>();
            ph->kind = Node::Kind::Phantom;
            ph->aux = cmd;
            ph->children = {parseArgument(depth + 1)};
            return ph;
        }

        // Accents & over/under lines/braces
        static const QSet<QString> accentCmds{
            "hat", "widehat", "bar", "overline", "underline", "vec", "tilde", "widetilde",
            "dot", "ddot", "check", "breve", "acute", "grave", "overbrace", "underbrace", "cancel"
        };
        if (accentCmds.contains(cmd)) {
            auto acc = std::make_shared<Node>();
            acc->kind = Node::Kind::Accent;
            acc->aux = cmd;
            acc->children = {parseArgument(depth + 1)};
            return acc;
        }
        if (cmd == "overset" || cmd == "underset" || cmd == "stackrel") {
            auto topOrBot = parseArgument(depth + 1);
            auto base = parseArgument(depth + 1);
            auto ou = std::make_shared<Node>();
            ou->kind = Node::Kind::OverUnder;
            ou->flag = (cmd != "underset");
            ou->children = {base, topOrBot};
            return ou;
        }
        if (cmd == "xrightarrow" || cmd == "xleftarrow") {
            if (peek().type == Token::Type::Char && peek().text == "[") {
                next();
                while (peek().type != Token::Type::End && !(peek().type == Token::Type::Char && peek().text == "]")) next();
                if (peek().type == Token::Type::Char) next();
            }
            auto label = parseArgument(depth + 1);
            auto arrow = std::make_shared<Node>();
            arrow->kind = Node::Kind::Symbol;
            arrow->text = cmd == "xrightarrow" ? QStringLiteral("\u27f6") : QStringLiteral("\u27f5");
            arrow->atomClass = AtomClass::Rel;
            auto ou = std::make_shared<Node>();
            ou->kind = Node::Kind::OverUnder;
            ou->flag = true;
            ou->children = {arrow, label};
            return ou;
        }

        // Named operators (\sin, \lim, \max, ...)
        const auto &ops = namedOperators();
        if (ops.contains(cmd)) {
            auto op = std::make_shared<Node>();
            op->kind = Node::Kind::TextRun;
            op->font = FontVariant::Roman;
            op->text = cmd;
            op->atomClass = AtomClass::Op;
            op->limitsMode = ops.value(cmd);
            return op;
        }
        if (cmd == "bmod" || cmd == "pmod") {
            auto op = std::make_shared<Node>();
            op->kind = Node::Kind::TextRun;
            op->font = FontVariant::Roman;
            op->text = cmd == "bmod" ? QStringLiteral("mod") : QStringLiteral("(mod)");
            op->atomClass = AtomClass::Bin;
            return op;
        }

        // Symbol table
        const auto &syms = symbolTable();
        const auto symIt = syms.constFind(cmd);
        if (symIt != syms.cend()) {
            auto sym = std::make_shared<Node>();
            sym->kind = Node::Kind::Symbol;
            sym->text = symIt->glyph;
            sym->atomClass = symIt->cls;
            sym->flag = symIt->italic;
            sym->limitsMode = symIt->limitsInDisplay;
            if (symIt->bigOp) sym->aux = QStringLiteral("bigop");
            else if (symIt->useAms) sym->aux = QStringLiteral("ams");
            return sym;
        }

        // Formatting/noop commands commonly found in LaTeX
        if (cmd == "notag" || cmd == "nonumber" || cmd == "strut" || cmd == "mathstrut") {
            auto n = std::make_shared<Node>();
            n->kind = Node::Kind::Row;
            return n;
        }

        error_ = QStringLiteral("KaTeX parse error: Undefined control sequence: \\%1").arg(cmd);
        return nullptr;
    }

    QString src_;
    QList<Token> tokens_;
    int pos_ = 0;
    QString error_;
};

// ============================================================
// Layout Box Model
// ============================================================
struct Box {
    qreal width = 0.0;
    qreal ascent = 0.0;
    qreal descent = 0.0;
    AtomClass atomClass = AtomClass::Ord;

    enum class DrawKind { Empty, Glyph, Rule, Radical, Delimiter, AccentDraw, FillRect, Container };
    DrawKind drawKind = DrawKind::Empty;

    QString text;
    QString aux;
    QFont font;
    QColor color;
    QColor bgColor;
    qreal strokeWidth = 1.0;
    bool strokeBox = false;
    QRectF rect;

    struct Child {
        std::shared_ptr<Box> box;
        qreal x = 0.0;
        qreal y = 0.0; // offset from parent baseline (negative = up, positive = down)
    };
    QList<Child> children;
};

using BoxPtr = std::shared_ptr<Box>;

struct LayoutEnv {
    qreal baseFontSize = 18.0;
    MathStyle style = MathStyle::Display;
    FontVariant fontVariant = FontVariant::Default;
    QColor color = Qt::black;

    [[nodiscard]] qreal fontSize() const { return baseFontSize * styleScale(style); }
    [[nodiscard]] qreal axisHeight() const { return fontSize() * 0.26; }
    [[nodiscard]] qreal ruleThickness() const { return qMax(0.85, fontSize() * 0.055); }
};

qreal interAtomSpace(AtomClass left, AtomClass right, MathStyle style) {
    if (style == MathStyle::Script || style == MathStyle::ScriptScript) {
        if (left == AtomClass::Op && (right == AtomClass::Ord || right == AtomClass::Op)) return 0.14;
        return 0.0;
    }
    if (left == AtomClass::Bin || right == AtomClass::Bin) {
        if ((left == AtomClass::Bin && right == AtomClass::Bin)
            || left == AtomClass::Open || left == AtomClass::Rel || left == AtomClass::Punct
            || right == AtomClass::Close || right == AtomClass::Rel || right == AtomClass::Punct) return 0.0;
        return 0.20;
    }
    if (left == AtomClass::Rel || right == AtomClass::Rel) {
        if (left == AtomClass::Open || right == AtomClass::Close) return 0.0;
        return 0.28;
    }
    if (left == AtomClass::Punct) return 0.18;
    if (left == AtomClass::Op && (right == AtomClass::Ord || right == AtomClass::Op || right == AtomClass::Inner)) return 0.18;
    if ((left == AtomClass::Ord || left == AtomClass::Close) && right == AtomClass::Op) return 0.18;
    return 0.0;
}

BoxPtr makeGlyphBox(const QString &text, const QFont &font, const QColor &color, AtomClass cls) {
    auto b = std::make_shared<Box>();
    b->drawKind = Box::DrawKind::Glyph;
    b->text = text;
    b->font = font;
    b->color = color;
    b->atomClass = cls;
    const QFontMetricsF fm(font);
    const QRectF tight = fm.tightBoundingRect(text);
    const qreal adv = fm.horizontalAdvance(text);
    b->width = font.italic() ? qMax(adv, tight.right() + 0.2) : qMax(adv, tight.right() + 0.5);
    b->ascent = qMax(fm.ascent() * 0.72, -tight.top() + 0.5);
    b->descent = qMax(0.0, tight.bottom() + 0.5);
    return b;
}

BoxPtr makeDelimiterBox(const QString &delim, qreal targetAscent, qreal targetDescent, const LayoutEnv &env) {
    auto b = std::make_shared<Box>();
    if (delim.isEmpty() || delim == ".") return b;
    const qreal totalH = qMax(env.fontSize() * 1.15, targetAscent + targetDescent);
    const qreal axis = env.axisHeight();
    const qreal half = qMax(targetAscent - axis, targetDescent + axis);
    const qreal symAsc = qMax(targetAscent, axis + half);
    const qreal symDesc = qMax(targetDescent, half - axis);
    b->ascent = symAsc;
    b->descent = symDesc;
    b->drawKind = Box::DrawKind::Delimiter;
    b->text = delim;
    b->color = env.color;
    b->strokeWidth = qMax(1.0, env.fontSize() * 0.068);
    if (delim == "(" || delim == ")") b->width = qBound(env.fontSize() * 0.34, totalH * 0.19, env.fontSize() * 0.72);
    else if (delim == "[" || delim == "]") b->width = qBound(env.fontSize() * 0.32, totalH * 0.16, env.fontSize() * 0.58);
    else if (delim == "{" || delim == "}") b->width = qBound(env.fontSize() * 0.44, totalH * 0.22, env.fontSize() * 0.85);
    else if (delim == "|") b->width = env.fontSize() * 0.28;
    else if (delim == "\u2225") b->width = env.fontSize() * 0.44;
    else b->width = qBound(env.fontSize() * 0.36, totalH * 0.20, env.fontSize() * 0.72);
    return b;
}

BoxPtr layoutNode(const NodePtr &node, LayoutEnv env, int depth = 0) { // NOLINT(misc-no-recursion)
    auto empty = std::make_shared<Box>();
    if (!node || depth > kMaxDepth) return empty;

    switch (node->kind) {
    case Node::Kind::Row: {
        auto box = std::make_shared<Box>();
        box->drawKind = Box::DrawKind::Container;
        qreal x = 0.0;
        AtomClass prevCls = AtomClass::Open; // Leading +/- treated as unary
        bool hasPrev = false;
        LayoutEnv curEnv = env;
        for (const auto &ch : node->children) {
            if (!ch) continue;
            if (ch->kind == Node::Kind::StyleSwitch) {
                curEnv.style = ch->style;
                continue;
            }
            auto cb = layoutNode(ch, curEnv, depth + 1);
            AtomClass curCls = cb->atomClass;
            if (curCls == AtomClass::Bin && (!hasPrev || prevCls == AtomClass::Bin || prevCls == AtomClass::Rel
                                             || prevCls == AtomClass::Open || prevCls == AtomClass::Punct || prevCls == AtomClass::Op)) {
                curCls = AtomClass::Ord;
            }
            if (hasPrev && ch->kind != Node::Kind::Space) {
                x += interAtomSpace(prevCls, curCls, curEnv.style) * curEnv.fontSize();
            }
            box->children.append({cb, x, 0.0});
            x += cb->width;
            box->ascent = qMax(box->ascent, cb->ascent);
            box->descent = qMax(box->descent, cb->descent);
            if (ch->kind != Node::Kind::Space) {
                prevCls = curCls;
                hasPrev = true;
            }
        }
        box->width = x;
        if (node->children.size() == 1 && !box->children.isEmpty()) box->atomClass = box->children.constFirst().box->atomClass;
        return box;
    }

    case Node::Kind::Space: {
        auto b = std::make_shared<Box>();
        b->width = node->spaceEm * env.fontSize();
        return b;
    }

    case Node::Kind::Symbol: {
        qreal px = env.fontSize();
        if (node->spaceEm > 0.0) px *= node->spaceEm;
        if (node->aux == "bigop") {
            const qreal opScale = (env.style == MathStyle::Display) ? 1.75 : 1.18;
            QFont f;
            const auto &ff = fonts();
            f.setFamilies({env.style == MathStyle::Display ? ff.size2 : ff.size1, ff.main, QStringLiteral("serif")});
            f.setPixelSize(qMax(10, qRound(px * opScale)));
            auto gb = makeGlyphBox(node->text, f, env.color, AtomClass::Op);
            // Center big operator vertically on math axis
            const qreal mid = (gb->ascent - gb->descent) / 2.0;
            const qreal shift = mid - env.axisHeight();
            auto wrap = std::make_shared<Box>();
            wrap->drawKind = Box::DrawKind::Container;
            wrap->atomClass = AtomClass::Op;
            wrap->width = gb->width;
            wrap->ascent = gb->ascent - shift;
            wrap->descent = gb->descent + shift;
            wrap->children.append({gb, 0.0, shift});
            return wrap;
        }
        FontVariant fv = env.fontVariant;
        if (node->aux == "ams" && fv == FontVariant::Default) fv = FontVariant::Blackboard;
        const bool isVar = (fv == FontVariant::Default) && node->flag;
        QFont font = makeFont(fv, px, isVar);
        return makeGlyphBox(node->text, font, env.color, node->atomClass);
    }

    case Node::Kind::TextRun: {
        QFont font = makeFont(node->font, env.fontSize(), false);
        return makeGlyphBox(node->text, font, env.color, node->atomClass);
    }

    case Node::Kind::Font: {
        LayoutEnv sub = env;
        sub.fontVariant = node->font;
        return node->children.isEmpty() ? empty : layoutNode(node->children.constFirst(), sub, depth + 1);
    }

    case Node::Kind::Color: {
        LayoutEnv sub = env;
        sub.color = node->color;
        return node->children.isEmpty() ? empty : layoutNode(node->children.constFirst(), sub, depth + 1);
    }

    case Node::Kind::ColorBox: {
        auto inner = node->children.isEmpty() ? empty : layoutNode(node->children.constFirst(), env, depth + 1);
        const qreal padX = env.fontSize() * 0.22;
        const qreal padY = env.fontSize() * 0.14;
        auto box = std::make_shared<Box>();
        box->drawKind = Box::DrawKind::FillRect;
        box->bgColor = node->bgColor;
        box->color = node->color.isValid() ? node->color : env.color;
        box->strokeBox = node->flag;
        box->strokeWidth = env.ruleThickness();
        box->width = inner->width + 2.0 * padX;
        box->ascent = inner->ascent + padY;
        box->descent = inner->descent + padY;
        box->children.append({inner, padX, 0.0});
        return box;
    }

    case Node::Kind::Phantom: {
        auto inner = node->children.isEmpty() ? empty : layoutNode(node->children.constFirst(), env, depth + 1);
        auto b = std::make_shared<Box>();
        if (node->aux != "vphantom") b->width = inner->width;
        if (node->aux != "hphantom") { b->ascent = inner->ascent; b->descent = inner->descent; }
        return b;
    }

    case Node::Kind::Frac: {
        LayoutEnv childEnv = env;
        if (node->aux == "d") childEnv.style = MathStyle::Display;
        else if (node->aux == "t") childEnv.style = MathStyle::Text;
        else childEnv.style = fracChildStyle(env.style);

        auto num = layoutNode(node->children.value(0), childEnv, depth + 1);
        auto den = layoutNode(node->children.value(1), childEnv, depth + 1);
        const qreal axis = env.axisHeight();
        const qreal rule = node->flag ? env.ruleThickness() : 0.0;
        const qreal gap = env.fontSize() * (env.style == MathStyle::Display ? 0.16 : 0.11);
        const qreal padX = env.fontSize() * 0.1;
        const qreal innerW = qMax(num->width, den->width);

        auto box = std::make_shared<Box>();
        box->drawKind = Box::DrawKind::Container;
        box->atomClass = AtomClass::Inner;
        box->width = innerW + 2.0 * padX;

        const qreal numBaseY = -(axis + rule / 2.0 + gap + num->descent);
        const qreal denBaseY = -(axis - rule / 2.0 - gap - den->ascent);

        box->children.append({num, padX + (innerW - num->width) / 2.0, numBaseY});
        if (node->flag) {
            auto bar = std::make_shared<Box>();
            bar->drawKind = Box::DrawKind::Rule;
            bar->color = env.color;
            bar->rect = QRectF(padX * 0.5, -axis - rule / 2.0, innerW + padX, rule);
            box->children.append({bar, 0.0, 0.0});
        }
        box->children.append({den, padX + (innerW - den->width) / 2.0, denBaseY});
        box->ascent = -numBaseY + num->ascent;
        box->descent = denBaseY + den->descent;
        return box;
    }

    case Node::Kind::Sqrt: {
        auto body = layoutNode(node->children.value(0), env, depth + 1);
        BoxPtr rootIdx;
        if (node->children.size() > 1 && node->children.at(1)) {
            LayoutEnv idxEnv = env;
            idxEnv.style = MathStyle::ScriptScript;
            rootIdx = layoutNode(node->children.at(1), idxEnv, depth + 1);
        }
        const qreal rule = env.ruleThickness();
        const qreal gap = env.fontSize() * 0.14;
        const qreal bodyAsc = qMax(body->ascent, env.fontSize() * 0.65);
        const qreal topY = -(bodyAsc + gap + rule);
        const qreal botY = qMax(body->descent, env.fontSize() * 0.06);
        const qreal radicalW = qMax(env.fontSize() * 0.58, (botY - topY) * 0.34);
        const qreal idxLead = rootIdx ? qMax(0.0, rootIdx->width - radicalW * 0.42) : 0.0;
        const qreal padRight = env.fontSize() * 0.08;

        auto box = std::make_shared<Box>();
        box->drawKind = Box::DrawKind::Radical;
        box->color = env.color;
        box->strokeWidth = rule;
        box->rect = QRectF(idxLead, topY, radicalW, botY - topY);
        box->width = idxLead + radicalW + body->width + padRight;
        box->ascent = -topY;
        box->descent = botY;
        if (rootIdx) {
            const qreal idxY = -(bodyAsc * 0.55 + rootIdx->descent);
            box->ascent = qMax(box->ascent, -idxY + rootIdx->ascent);
            box->children.append({rootIdx, 0.0, idxY});
        }
        box->children.append({body, idxLead + radicalW, 0.0});
        return box;
    }

    case Node::Kind::Scripts: {
        const auto baseNode = node->children.value(0);
        const auto subNode = node->children.value(1);
        const auto supNode = node->children.value(2);
        auto base = layoutNode(baseNode, env, depth + 1);

        LayoutEnv scEnv = env;
        scEnv.style = scriptStyle(env.style);
        auto sub = subNode ? layoutNode(subNode, scEnv, depth + 1) : nullptr;
        auto sup = supNode ? layoutNode(supNode, scEnv, depth + 1) : nullptr;

        const bool useLimits = node->forceLimits
            || (!node->forceNoLimits && env.style == MathStyle::Display && baseNode && baseNode->limitsMode);

        auto box = std::make_shared<Box>();
        box->drawKind = Box::DrawKind::Container;
        box->atomClass = base->atomClass;

        if (useLimits) {
            const qreal gap = env.fontSize() * 0.14;
            const qreal maxW = qMax(base->width, qMax(sub ? sub->width : 0.0, sup ? sup->width : 0.0));
            box->width = maxW;
            box->ascent = base->ascent;
            box->descent = base->descent;
            box->children.append({base, (maxW - base->width) / 2.0, 0.0});
            if (sup) {
                const qreal supY = -(base->ascent + gap + sup->descent);
                box->children.append({sup, (maxW - sup->width) / 2.0, supY});
                box->ascent = -supY + sup->ascent;
            }
            if (sub) {
                const qreal subY = base->descent + gap + sub->ascent;
                box->children.append({sub, (maxW - sub->width) / 2.0, subY});
                box->descent = subY + sub->descent;
            }
            return box;
        }

        // Side scripts
        const qreal scriptX = base->width + env.fontSize() * 0.015;
        qreal supY = -(base->ascent * 0.56 + (sup ? sup->descent * 0.3 : 0.0));
        qreal subY = qMax(base->descent * 0.55, env.fontSize() * 0.24);
        if (sup && sub) {
            const qreal minSep = env.fontSize() * 0.14;
            const qreal curSep = (subY - sub->ascent) - (supY + sup->descent);
            if (curSep < minSep) {
                const qreal delta = (minSep - curSep) / 2.0;
                supY -= delta;
                subY += delta;
            }
        }
        box->children.append({base, 0.0, 0.0});
        qreal maxRight = base->width;
        box->ascent = base->ascent;
        box->descent = base->descent;
        if (sup) {
            box->children.append({sup, scriptX, supY});
            maxRight = qMax(maxRight, scriptX + sup->width);
            box->ascent = qMax(box->ascent, -supY + sup->ascent);
        }
        if (sub) {
            box->children.append({sub, scriptX, subY});
            maxRight = qMax(maxRight, scriptX + sub->width);
            box->descent = qMax(box->descent, subY + sub->descent);
        }
        box->width = maxRight;
        return box;
    }

    case Node::Kind::Delimited: {
        auto body = node->children.isEmpty() ? empty : layoutNode(node->children.constFirst(), env, depth + 1);
        auto leftD = makeDelimiterBox(node->text, body->ascent, body->descent, env);
        auto rightD = makeDelimiterBox(node->aux, body->ascent, body->descent, env);
        const qreal pad = env.fontSize() * 0.08;
        auto box = std::make_shared<Box>();
        box->drawKind = Box::DrawKind::Container;
        box->atomClass = AtomClass::Inner;
        qreal x = 0.0;
        if (leftD->width > 0.0) {
            box->children.append({leftD, x, 0.0});
            x += leftD->width + pad;
        }
        box->children.append({body, x, 0.0});
        x += body->width;
        if (rightD->width > 0.0) {
            x += pad;
            box->children.append({rightD, x, 0.0});
            x += rightD->width;
        }
        box->width = x;
        box->ascent = qMax(body->ascent, qMax(leftD->ascent, rightD->ascent));
        box->descent = qMax(body->descent, qMax(leftD->descent, rightD->descent));
        return box;
    }

    case Node::Kind::Matrix: {
        const auto &envName = node->aux;
        LayoutEnv cellEnv = env;
        if (envName == "smallmatrix") cellEnv.style = MathStyle::Script;
        else if (envName != "dcases" && envName != "aligned" && envName != "align" && envName != "align*"
                 && envName != "gathered" && envName != "gather" && envName != "gather*" && envName != "split") {
            cellEnv.style = MathStyle::Text;
        }
        const int numRows = static_cast<int>(node->rows.size());
        int numCols = 0;
        for (const auto &r : node->rows) numCols = qMax(numCols, static_cast<int>(r.size()));
        if (numRows == 0 || numCols == 0) return empty;

        QList<QList<BoxPtr>> grid(numRows);
        QList<qreal> colW(numCols, 0.0);
        QList<qreal> rowAsc(numRows, env.fontSize() * 0.72);
        QList<qreal> rowDesc(numRows, env.fontSize() * 0.25);

        for (int r = 0; r < numRows; ++r) {
            grid[r].reserve(numCols);
            for (int c = 0; c < numCols; ++c) {
                auto cb = (c < node->rows.at(r).size()) ? layoutNode(node->rows.at(r).at(c), cellEnv, depth + 1) : empty;
                grid[r].append(cb);
                colW[c] = qMax(colW[c], cb->width);
                rowAsc[r] = qMax(rowAsc[r], cb->ascent);
                rowDesc[r] = qMax(rowDesc[r], cb->descent);
            }
        }

        const bool isAligned = (envName == "aligned" || envName == "align" || envName == "align*" || envName == "split");
        const bool isCases = (envName == "cases" || envName == "dcases" || envName == "rcases");
        const qreal colGap = isAligned ? env.fontSize() * 0.25 : env.fontSize() * (isCases ? 0.9 : 0.75);
        const qreal rowGap = env.fontSize() * 0.35;

        qreal totalH = 0.0;
        for (int r = 0; r < numRows; ++r) {
            totalH += rowAsc[r] + rowDesc[r];
            if (r + 1 < numRows) totalH += rowGap;
        }
        qreal totalW = 0.0;
        for (int c = 0; c < numCols; ++c) {
            totalW += colW[c];
            if (c + 1 < numCols) totalW += (isAligned && c % 2 == 0) ? 0.0 : colGap;
        }

        const qreal axis = env.axisHeight();
        const qreal startY = -(totalH / 2.0 + axis);
        auto box = std::make_shared<Box>();
        box->drawKind = Box::DrawKind::Container;
        box->width = totalW;
        box->ascent = -startY;
        box->descent = totalH + startY;

        // Parse array column alignments if present (ignoring '|' separators)
        QString aligns;
        for (const QChar ch : node->text) {
            if (ch == 'l' || ch == 'c' || ch == 'r') aligns.append(ch);
        }

        qreal curY = startY;
        for (int r = 0; r < numRows; ++r) {
            const qreal baseY = curY + rowAsc[r];
            qreal curX = 0.0;
            for (int c = 0; c < numCols; ++c) {
                const auto &cb = grid[r][c];
                qreal dx = 0.0;
                if (isAligned) {
                    dx = (c % 2 == 0) ? (colW[c] - cb->width) : 0.0;
                } else if (isCases) {
                    dx = 0.0;
                } else if (c < aligns.size()) {
                    const QChar a = aligns.at(c);
                    dx = (a == 'l') ? 0.0 : (a == 'r' ? (colW[c] - cb->width) : (colW[c] - cb->width) / 2.0);
                } else {
                    dx = (colW[c] - cb->width) / 2.0;
                }
                box->children.append({cb, curX + dx, baseY});
                curX += colW[c] + ((isAligned && c % 2 == 0) ? 0.0 : colGap);
            }
            curY += rowAsc[r] + rowDesc[r] + rowGap;
        }
        return box;
    }

    case Node::Kind::Accent: {
        auto inner = node->children.isEmpty() ? empty : layoutNode(node->children.constFirst(), env, depth + 1);
        const auto &cmd = node->aux;
        const qreal rule = env.ruleThickness();
        const qreal gap = env.fontSize() * 0.12;
        auto box = std::make_shared<Box>();
        box->drawKind = Box::DrawKind::AccentDraw;
        box->aux = cmd;
        box->color = env.color;
        box->strokeWidth = rule;
        box->width = inner->width;
        box->children.append({inner, 0.0, 0.0});
        if (cmd == "underline" || cmd == "underbrace") {
            const qreal extra = cmd == "underbrace" ? env.fontSize() * 0.32 : (gap + rule);
            box->ascent = inner->ascent;
            box->descent = inner->descent + extra;
            box->rect = QRectF(0.0, inner->descent + gap, inner->width, extra - gap);
        } else {
            const qreal extra = (cmd == "overbrace" || cmd == "widehat" || cmd == "widetilde" || cmd == "vec")
                ? env.fontSize() * 0.32 : env.fontSize() * 0.22;
            box->ascent = inner->ascent + extra;
            box->descent = inner->descent;
            box->rect = QRectF(0.0, -(inner->ascent + extra), inner->width, extra - gap * 0.5);
        }
        return box;
    }

    case Node::Kind::OverUnder: {
        auto base = layoutNode(node->children.value(0), env, depth + 1);
        LayoutEnv subEnv = env;
        subEnv.style = scriptStyle(env.style);
        auto label = layoutNode(node->children.value(1), subEnv, depth + 1);
        const qreal gap = env.fontSize() * 0.12;
        const qreal maxW = qMax(base->width, label->width);
        auto box = std::make_shared<Box>();
        box->drawKind = Box::DrawKind::Container;
        box->atomClass = base->atomClass;
        box->width = maxW;
        box->children.append({base, (maxW - base->width) / 2.0, 0.0});
        if (node->flag) {
            const qreal topY = -(base->ascent + gap + label->descent);
            box->children.append({label, (maxW - label->width) / 2.0, topY});
            box->ascent = -topY + label->ascent;
            box->descent = base->descent;
        } else {
            const qreal botY = base->descent + gap + label->ascent;
            box->children.append({label, (maxW - label->width) / 2.0, botY});
            box->ascent = base->ascent;
            box->descent = botY + label->descent;
        }
        return box;
    }

    case Node::Kind::StyleSwitch:
        return empty;
    }
    return empty;
}

// ============================================================
// Painting
// ============================================================
void paintDelimiter(QPainter &painter, const Box &box, qreal x, qreal baselineY) {
    const qreal top = baselineY - box.ascent;
    const qreal bot = baselineY + box.descent;
    const qreal h = bot - top;
    const qreal w = box.width;
    const qreal midY = (top + bot) / 2.0;
    const QString &d = box.text;

    painter.save();
    painter.setPen(QPen(box.color, box.strokeWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);

    if (d == "(" || d == ")") {
        const bool left = (d == "(");
        const qreal xOuter = left ? (x + w * 0.82) : (x + w * 0.18);
        const qreal xCurve = left ? (x + w * 0.12) : (x + w * 0.88);
        QPainterPath path;
        path.moveTo(xOuter, top + 0.5);
        path.quadTo(xCurve, midY, xOuter, bot - 0.5);
        painter.drawPath(path);
    } else if (d == "[" || d == "]") {
        const bool left = (d == "[");
        const qreal xBar = left ? (x + w * 0.32) : (x + w * 0.68);
        const qreal xTip = left ? (x + w * 0.88) : (x + w * 0.12);
        QPainterPath path;
        path.moveTo(xTip, top + 0.5);
        path.lineTo(xBar, top + 0.5);
        path.lineTo(xBar, bot - 0.5);
        path.lineTo(xTip, bot - 0.5);
        painter.drawPath(path);
    } else if (d == "{" || d == "}") {
        const bool left = (d == "{");
        const qreal xTip = left ? (x + w * 0.12) : (x + w * 0.88);
        const qreal xMid = x + w * 0.5;
        const qreal xEnd = left ? (x + w * 0.88) : (x + w * 0.12);
        const qreal r = qMin(h * 0.14, w * 0.42);
        QPainterPath path;
        path.moveTo(xEnd, top + 0.5);
        path.quadTo(xMid, top + 0.5, xMid, top + r);
        path.lineTo(xMid, midY - r);
        path.quadTo(xMid, midY, xTip, midY);
        path.quadTo(xMid, midY, xMid, midY + r);
        path.lineTo(xMid, bot - r);
        path.quadTo(xMid, bot - 0.5, xEnd, bot - 0.5);
        painter.drawPath(path);
    } else if (d == "|") {
        painter.drawLine(QPointF(x + w / 2.0, top + 0.5), QPointF(x + w / 2.0, bot - 0.5));
    } else if (d == "\u2225") {
        painter.drawLine(QPointF(x + w * 0.32, top + 0.5), QPointF(x + w * 0.32, bot - 0.5));
        painter.drawLine(QPointF(x + w * 0.68, top + 0.5), QPointF(x + w * 0.68, bot - 0.5));
    } else if (d == "\u230a" || d == "\u230b") {
        const bool left = (d == "\u230a");
        const qreal xBar = left ? (x + w * 0.32) : (x + w * 0.68);
        const qreal xTip = left ? (x + w * 0.88) : (x + w * 0.12);
        QPainterPath path;
        path.moveTo(xBar, top + 0.5);
        path.lineTo(xBar, bot - 0.5);
        path.lineTo(xTip, bot - 0.5);
        painter.drawPath(path);
    } else if (d == "\u2308" || d == "\u2309") {
        const bool left = (d == "\u2308");
        const qreal xBar = left ? (x + w * 0.32) : (x + w * 0.68);
        const qreal xTip = left ? (x + w * 0.88) : (x + w * 0.12);
        QPainterPath path;
        path.moveTo(xTip, top + 0.5);
        path.lineTo(xBar, top + 0.5);
        path.lineTo(xBar, bot - 0.5);
        painter.drawPath(path);
    } else if (d == "\u27e8" || d == "\u27e9") {
        const bool left = (d == "\u27e8");
        const qreal xOut = left ? (x + w * 0.85) : (x + w * 0.15);
        const qreal xIn = left ? (x + w * 0.15) : (x + w * 0.85);
        QPainterPath path;
        path.moveTo(xOut, top + 0.5);
        path.lineTo(xIn, midY);
        path.lineTo(xOut, bot - 0.5);
        painter.drawPath(path);
    } else if (d == "/" || d == "\\") {
        const bool slash = (d == "/");
        painter.drawLine(QPointF(slash ? x + w * 0.85 : x + w * 0.15, top + 0.5),
                         QPointF(slash ? x + w * 0.15 : x + w * 0.85, bot - 0.5));
    }
    painter.restore();
}

void paintAccent(QPainter &painter, const Box &box, qreal x, qreal baselineY) {
    const QRectF r = box.rect.translated(x, baselineY);
    const auto &cmd = box.aux;
    painter.save();
    painter.setPen(QPen(box.color, box.strokeWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    if (cmd == "overline" || cmd == "bar" || cmd == "underline") {
        const qreal y = (cmd == "underline") ? r.top() + box.strokeWidth / 2.0 : r.bottom() - box.strokeWidth / 2.0;
        painter.drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
    } else if (cmd == "hat" || cmd == "widehat") {
        QPainterPath p;
        p.moveTo(r.left() + r.width() * 0.1, r.bottom());
        p.lineTo(r.center().x(), r.top());
        p.lineTo(r.right() - r.width() * 0.1, r.bottom());
        painter.drawPath(p);
    } else if (cmd == "check") {
        QPainterPath p;
        p.moveTo(r.left() + r.width() * 0.1, r.top());
        p.lineTo(r.center().x(), r.bottom());
        p.lineTo(r.right() - r.width() * 0.1, r.top());
        painter.drawPath(p);
    } else if (cmd == "vec") {
        const qreal y = r.center().y();
        painter.drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
        painter.drawLine(QPointF(r.right() - 3.0, y - 2.2), QPointF(r.right(), y));
        painter.drawLine(QPointF(r.right() - 3.0, y + 2.2), QPointF(r.right(), y));
    } else if (cmd == "tilde" || cmd == "widetilde") {
        QPainterPath p;
        p.moveTo(r.left(), r.center().y() + 1.2);
        p.cubicTo(r.left() + r.width() * 0.33, r.top(), r.left() + r.width() * 0.67, r.bottom(), r.right(), r.center().y() - 1.2);
        painter.drawPath(p);
    } else if (cmd == "dot" || cmd == "ddot") {
        painter.setBrush(box.color);
        painter.setPen(Qt::NoPen);
        const qreal rad = qMax(1.0, box.strokeWidth * 0.9);
        if (cmd == "dot") {
            painter.drawEllipse(QPointF(r.center().x(), r.center().y()), rad, rad);
        } else {
            painter.drawEllipse(QPointF(r.center().x() - rad * 2.0, r.center().y()), rad, rad);
            painter.drawEllipse(QPointF(r.center().x() + rad * 2.0, r.center().y()), rad, rad);
        }
    } else if (cmd == "overbrace" || cmd == "underbrace") {
        const bool over = (cmd == "overbrace");
        const qreal yEdge = over ? r.bottom() : r.top();
        const qreal yTip = over ? r.top() : r.bottom();
        const qreal yMid = r.center().y();
        QPainterPath p;
        p.moveTo(r.left(), yEdge);
        p.quadTo(r.left(), yMid, r.left() + qMin(r.width() * 0.2, 6.0), yMid);
        p.lineTo(r.center().x() - qMin(r.width() * 0.15, 5.0), yMid);
        p.quadTo(r.center().x(), yMid, r.center().x(), yTip);
        p.quadTo(r.center().x(), yMid, r.center().x() + qMin(r.width() * 0.15, 5.0), yMid);
        p.lineTo(r.right() - qMin(r.width() * 0.2, 6.0), yMid);
        p.quadTo(r.right(), yMid, r.right(), yEdge);
        painter.drawPath(p);
    } else if (cmd == "cancel") {
        painter.drawLine(QPointF(x, baselineY + box.descent), QPointF(x + box.width, baselineY - box.ascent));
    } else if (cmd == "breve") {
        QPainterPath p;
        p.moveTo(r.left() + r.width() * 0.15, r.top());
        p.quadTo(r.center().x(), r.bottom(), r.right() - r.width() * 0.15, r.top());
        painter.drawPath(p);
    } else if (cmd == "acute" || cmd == "grave") {
        const bool acute = (cmd == "acute");
        painter.drawLine(QPointF(r.center().x() + (acute ? 2.0 : -2.0), r.top()),
                         QPointF(r.center().x() + (acute ? -2.0 : 2.0), r.bottom()));
    }
    painter.restore();
}

void paintBox(QPainter &painter, const BoxPtr &root, qreal originX, qreal originY) {
    struct Item {
        BoxPtr box;
        qreal x;
        qreal y;
    };
    QList<Item> stack{{root, originX, originY}};
    while (!stack.isEmpty()) {
        const auto cur = stack.takeLast();
        const auto &b = *cur.box;
        switch (b.drawKind) {
        case Box::DrawKind::Glyph:
            painter.setFont(b.font);
            painter.setPen(b.color);
            painter.drawText(QPointF(cur.x, cur.y), b.text);
            break;
        case Box::DrawKind::Rule:
            painter.fillRect(b.rect.translated(cur.x, cur.y), b.color);
            break;
        case Box::DrawKind::Delimiter:
            paintDelimiter(painter, b, cur.x, cur.y);
            break;
        case Box::DrawKind::Radical: {
            const QRectF r = b.rect.translated(cur.x, cur.y);
            painter.save();
            painter.setPen(QPen(b.color, b.strokeWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.setBrush(Qt::NoBrush);
            QPainterPath p;
            p.moveTo(r.left(), r.top() + r.height() * 0.56);
            p.lineTo(r.left() + r.width() * 0.24, r.top() + r.height() * 0.50);
            p.lineTo(r.left() + r.width() * 0.48, r.bottom() - b.strokeWidth * 0.5);
            p.lineTo(r.right(), r.top() + b.strokeWidth * 0.5);
            p.lineTo(cur.x + b.width, r.top() + b.strokeWidth * 0.5);
            painter.drawPath(p);
            painter.restore();
            break;
        }
        case Box::DrawKind::FillRect: {
            const QRectF boxRect(cur.x, cur.y - b.ascent, b.width, b.ascent + b.descent);
            if (b.bgColor.isValid()) painter.fillRect(boxRect, b.bgColor);
            if (b.strokeBox) {
                painter.save();
                painter.setPen(QPen(b.color, b.strokeWidth));
                painter.setBrush(Qt::NoBrush);
                painter.drawRect(boxRect.adjusted(0.5, 0.5, -0.5, -0.5));
                painter.restore();
            }
            break;
        }
        case Box::DrawKind::AccentDraw:
            paintAccent(painter, b, cur.x, cur.y);
            break;
        case Box::DrawKind::Empty:
        case Box::DrawKind::Container:
            break;
        }
        for (int i = static_cast<int>(b.children.size()) - 1; i >= 0; --i) {
            const auto &ch = b.children.at(i);
            if (ch.box) stack.append({ch.box, cur.x + ch.x, cur.y + ch.y});
        }
    }
}
} // namespace

void MathRenderer::ensureFontsLoaded() {
    (void)fonts();
}

QString MathRenderer::stripDelimiters(const QString &raw, bool *displayOut) {
    auto s = raw.trimmed();
    bool display = false;
    if (s.size() >= 4 && ((s.startsWith("$$") && s.endsWith("$$")) || (s.startsWith("\\[") && s.endsWith("\\]")))) {
        s = s.mid(2, s.size() - 4).trimmed();
        display = true;
    } else if (s.size() >= 4 && s.startsWith("\\(") && s.endsWith("\\)")) {
        s = s.mid(2, s.size() - 4).trimmed();
        display = false;
    } else if (s.size() >= 2 && s.startsWith('$') && s.endsWith('$')) {
        s = s.mid(1, s.size() - 2).trimmed();
        display = false;
    }
    if (displayOut) *displayOut = display;
    return s;
}

bool MathRenderer::validate(const QString &tex, QString *error) {
    const auto trimmed = tex.trimmed();
    if (trimmed.isEmpty()) {
        if (error) *error = QStringLiteral("KaTeX parse error: Empty formula");
        return false;
    }
    Parser parser(trimmed);
    (void)parser.parseDocument();
    if (!parser.error().isEmpty()) {
        if (error) *error = parser.error();
        return false;
    }
    return true;
}

MathRenderer::Result MathRenderer::render(const QString &tex, bool displayMode, qreal fontSizePx,
                                          const QColor &foreground, qreal dpr, bool encodePng) {
    ensureFontsLoaded();
    Result result;
    const auto trimmed = tex.trimmed();
    if (trimmed.isEmpty()) {
        result.error = QStringLiteral("KaTeX parse error: Empty formula");
        return result;
    }
    Parser parser(trimmed);
    const auto ast = parser.parseDocument();
    if (!parser.error().isEmpty()) {
        result.error = parser.error();
        return result;
    }

    LayoutEnv env;
    env.baseFontSize = qMax(8.0, fontSizePx);
    env.style = displayMode ? MathStyle::Display : MathStyle::Text;
    env.color = foreground.isValid() ? foreground : Qt::black;
    const auto rootBox = layoutNode(ast, env, 0);

    const qreal padX = displayMode ? 4.0 : 2.0;
    const qreal padY = displayMode ? 4.0 : 2.0;
    const qreal logicalW = qMax(2.0, std::ceil(rootBox->width + 2.0 * padX));
    const qreal baseline = std::ceil(rootBox->ascent + padY);
    const qreal descent = std::ceil(rootBox->descent + padY);
    const qreal logicalH = qMax(2.0, baseline + descent);

    const qreal scale = qMax(1.0, dpr);
    QImage image(QSize(qCeil(logicalW * scale), qCeil(logicalH * scale)), QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(scale);
    image.fill(Qt::transparent);

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    paintBox(painter, rootBox, padX, baseline);
    painter.end();

    if (encodePng) {
        QBuffer buffer;
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "PNG");
        result.png = buffer.data();
    }

    result.image = std::move(image);
    result.logicalSize = QSizeF(logicalW, logicalH);
    result.baseline = baseline;
    result.descent = descent;
    return result;
}
