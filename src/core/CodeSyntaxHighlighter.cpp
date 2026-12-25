#include "CodeSyntaxHighlighter.h"

#include <AbstractHighlighter>
#include <Definition>
#include <Format>
#include <QHash>
#include <QRegularExpression>
#include <Repository>
#include <State>
#include <Theme>
#include <vtextedit/vtexteditor.h>

namespace {
QString normalizedLanguage(const QString &language) {
    return language.section(QRegularExpression("\\s+"), 0, 0).trimmed().toLower();
}

KSyntaxHighlighting::Definition definitionForLanguage(const QString &language) {
    const auto normalized = normalizedLanguage(language);
    if (normalized.isEmpty() || CodeSyntaxHighlighter::isPlainLanguage(normalized)) return {};
    static const QHash<QString, QString> aliases = {
        {QStringLiteral("c"), QStringLiteral("C")},
        {QStringLiteral("h"), QStringLiteral("C")},
        {QStringLiteral("cpp"), QStringLiteral("C++")},
        {QStringLiteral("c++"), QStringLiteral("C++")},
        {QStringLiteral("cc"), QStringLiteral("C++")},
        {QStringLiteral("cxx"), QStringLiteral("C++")},
        {QStringLiteral("hpp"), QStringLiteral("C++")},
        {QStringLiteral("hh"), QStringLiteral("C++")},
        {QStringLiteral("hxx"), QStringLiteral("C++")},
        {QStringLiteral("py"), QStringLiteral("Python")},
        {QStringLiteral("python"), QStringLiteral("Python")},
        {QStringLiteral("python3"), QStringLiteral("Python")},
        {QStringLiteral("pyplot"), QStringLiteral("Python")},
        {QStringLiteral("js"), QStringLiteral("JavaScript")},
        {QStringLiteral("javascript"), QStringLiteral("JavaScript")},
        {QStringLiteral("jsx"), QStringLiteral("JavaScript React (JSX)")},
        {QStringLiteral("mjs"), QStringLiteral("JavaScript")},
        {QStringLiteral("cjs"), QStringLiteral("JavaScript")},
        {QStringLiteral("ts"), QStringLiteral("TypeScript")},
        {QStringLiteral("typescript"), QStringLiteral("TypeScript")},
        {QStringLiteral("tsx"), QStringLiteral("TypeScript React (TSX)")},
        {QStringLiteral("sh"), QStringLiteral("Bash")},
        {QStringLiteral("bash"), QStringLiteral("Bash")},
        {QStringLiteral("shell"), QStringLiteral("Bash")},
        {QStringLiteral("zsh"), QStringLiteral("Zsh")},
        {QStringLiteral("fish"), QStringLiteral("Fish")},
        {QStringLiteral("ps1"), QStringLiteral("PowerShell")},
        {QStringLiteral("powershell"), QStringLiteral("PowerShell")},
        {QStringLiteral("bat"), QStringLiteral("MS-DOS Batch")},
        {QStringLiteral("cmd"), QStringLiteral("MS-DOS Batch")},
        {QStringLiteral("dosbat"), QStringLiteral("MS-DOS Batch")},
        {QStringLiteral("cs"), QStringLiteral("C#")},
        {QStringLiteral("csharp"), QStringLiteral("C#")},
        {QStringLiteral("go"), QStringLiteral("Go")},
        {QStringLiteral("golang"), QStringLiteral("Go")},
        {QStringLiteral("rs"), QStringLiteral("Rust")},
        {QStringLiteral("rust"), QStringLiteral("Rust")},
        {QStringLiteral("rb"), QStringLiteral("Ruby")},
        {QStringLiteral("ruby"), QStringLiteral("Ruby")},
        {QStringLiteral("java"), QStringLiteral("Java")},
        {QStringLiteral("kt"), QStringLiteral("Kotlin")},
        {QStringLiteral("kotlin"), QStringLiteral("Kotlin")},
        {QStringLiteral("swift"), QStringLiteral("Swift")},
        {QStringLiteral("scala"), QStringLiteral("Scala")},
        {QStringLiteral("dart"), QStringLiteral("Dart")},
        {QStringLiteral("php"), QStringLiteral("PHP (HTML)")},
        {QStringLiteral("pl"), QStringLiteral("Perl")},
        {QStringLiteral("perl"), QStringLiteral("Perl")},
        {QStringLiteral("lua"), QStringLiteral("Lua")},
        {QStringLiteral("r"), QStringLiteral("R Script")},
        {QStringLiteral("sql"), QStringLiteral("SQL")},
        {QStringLiteral("mysql"), QStringLiteral("SQL (MySQL)")},
        {QStringLiteral("postgresql"), QStringLiteral("SQL (PostgreSQL)")},
        {QStringLiteral("pgsql"), QStringLiteral("SQL (PostgreSQL)")},
        {QStringLiteral("html"), QStringLiteral("HTML")},
        {QStringLiteral("htm"), QStringLiteral("HTML")},
        {QStringLiteral("xml"), QStringLiteral("XML")},
        {QStringLiteral("svg"), QStringLiteral("XML")},
        {QStringLiteral("css"), QStringLiteral("CSS")},
        {QStringLiteral("scss"), QStringLiteral("SCSS")},
        {QStringLiteral("sass"), QStringLiteral("SASS")},
        {QStringLiteral("less"), QStringLiteral("LESSCSS")},
        {QStringLiteral("json"), QStringLiteral("JSON")},
        {QStringLiteral("json5"), QStringLiteral("JSON")},
        {QStringLiteral("jsonc"), QStringLiteral("JSON")},
        {QStringLiteral("yml"), QStringLiteral("YAML")},
        {QStringLiteral("yaml"), QStringLiteral("YAML")},
        {QStringLiteral("toml"), QStringLiteral("TOML")},
        {QStringLiteral("ini"), QStringLiteral("INI Files")},
        {QStringLiteral("conf"), QStringLiteral("INI Files")},
        {QStringLiteral("md"), QStringLiteral("Markdown")},
        {QStringLiteral("markdown"), QStringLiteral("Markdown")},
        {QStringLiteral("cmake"), QStringLiteral("CMake")},
        {QStringLiteral("dockerfile"), QStringLiteral("Dockerfile")},
        {QStringLiteral("docker"), QStringLiteral("Dockerfile")},
        {QStringLiteral("makefile"), QStringLiteral("Makefile")},
        {QStringLiteral("make"), QStringLiteral("Makefile")},
        {QStringLiteral("diff"), QStringLiteral("Diff")},
        {QStringLiteral("patch"), QStringLiteral("Diff")},
        {QStringLiteral("tex"), QStringLiteral("LaTeX")},
        {QStringLiteral("latex"), QStringLiteral("LaTeX")},
        {QStringLiteral("objc"), QStringLiteral("Objective-C")},
        {QStringLiteral("objective-c"), QStringLiteral("Objective-C")},
        {QStringLiteral("objectivec"), QStringLiteral("Objective-C")},
        {QStringLiteral("proto"), QStringLiteral("Protobuf")},
        {QStringLiteral("protobuf"), QStringLiteral("Protobuf")},
        {QStringLiteral("graphql"), QStringLiteral("GraphQL")},
        {QStringLiteral("verilog"), QStringLiteral("Verilog")},
        {QStringLiteral("sv"), QStringLiteral("SystemVerilog")},
        {QStringLiteral("systemverilog"), QStringLiteral("SystemVerilog")},
        {QStringLiteral("vhdl"), QStringLiteral("VHDL")},
        {QStringLiteral("asm"), QStringLiteral("Intel x86 (NASM)")},
        {QStringLiteral("nasm"), QStringLiteral("Intel x86 (NASM)")},
        {QStringLiteral("hs"), QStringLiteral("Haskell")},
        {QStringLiteral("haskell"), QStringLiteral("Haskell")},
        {QStringLiteral("ex"), QStringLiteral("Elixir")},
        {QStringLiteral("elixir"), QStringLiteral("Elixir")},
        {QStringLiteral("erl"), QStringLiteral("Erlang")},
        {QStringLiteral("erlang"), QStringLiteral("Erlang")},
        {QStringLiteral("clj"), QStringLiteral("Clojure")},
        {QStringLiteral("clojure"), QStringLiteral("Clojure")},
        {QStringLiteral("groovy"), QStringLiteral("Groovy")},
        {QStringLiteral("vim"), QStringLiteral("Vim Script")},
        {QStringLiteral("nginx"), QStringLiteral("Nginx Configuration")},
        {QStringLiteral("apache"), QStringLiteral("Apache Configuration")},
    };
    auto &repo = CodeSyntaxHighlighter::repository();
    const auto mapped = aliases.value(normalized);
    if (!mapped.isEmpty()) {
        auto def = repo.definitionForName(mapped);
        if (def.isValid()) return def;
    }
    const auto raw = language.section(QRegularExpression("\\s+"), 0, 0).trimmed();
    auto def = repo.definitionForName(raw);
    if (def.isValid()) return def;
    auto defs = repo.definitionsForFileName(QStringLiteral("qsnote.") + normalized);
    if (!defs.isEmpty()) return defs.constFirst();
    defs = repo.definitionsForFileName(raw);
    if (!defs.isEmpty()) return defs.constFirst();
    const auto allDefs = repo.definitions();
    for (const auto &candidate : allDefs) {
        if (candidate.name().compare(normalized, Qt::CaseInsensitive) == 0) return candidate;
    }
    return {};
}

struct StyleSpec {
    QString cssClass;
    QColor color;
};

StyleSpec styleForTextStyle(KSyntaxHighlighting::Theme::TextStyle textStyle, bool dark) {
    using TS = KSyntaxHighlighting::Theme;
    switch (textStyle) {
    case TS::Comment:
    case TS::Documentation:
    case TS::Annotation:
    case TS::CommentVar:
    case TS::RegionMarker:
        return {QStringLiteral("comment"), QColor(dark ? "#7f8794" : "#708090")};
    case TS::Keyword:
    case TS::ControlFlow:
    case TS::Import:
    case TS::Preprocessor:
        return {QStringLiteral("keyword"), QColor(dark ? "#c678dd" : "#0077aa")};
    case TS::Function:
        return {QStringLiteral("function"), QColor(dark ? "#61aeee" : "#dd4a68")};
    case TS::DataType:
    case TS::Extension:
        return {QStringLiteral("class-name"), QColor(dark ? "#61aeee" : "#dd4a68")};
    case TS::String:
    case TS::VerbatimString:
    case TS::SpecialString:
    case TS::Char:
    case TS::SpecialChar:
        return {QStringLiteral("string"), QColor(dark ? "#98c379" : "#669900")};
    case TS::BuiltIn:
    case TS::Attribute:
        return {QStringLiteral("builtin"), QColor(dark ? "#98c379" : "#669900")};
    case TS::DecVal:
    case TS::BaseN:
    case TS::Float:
        return {QStringLiteral("number"), QColor(dark ? "#d19a66" : "#990055")};
    case TS::Constant:
        return {QStringLiteral("constant"), QColor(dark ? "#d19a66" : "#990055")};
    case TS::Operator:
        return {QStringLiteral("operator"), QColor(dark ? "#56b6c2" : "#9a6e3a")};
    case TS::Variable:
    case TS::Warning:
    case TS::Alert:
    case TS::Error:
    case TS::Information:
        return {QStringLiteral("variable"), QColor(dark ? "#e06c75" : "#ee9900")};
    case TS::Normal:
    case TS::Others:
    default:
        return {};
    }
}

class LineCollector final : public KSyntaxHighlighting::AbstractHighlighter {
public:
    explicit LineCollector(bool dark) : dark_(dark) {}

    QList<CodeSyntaxHighlighter::Token> collectLine(const QString &line, KSyntaxHighlighting::State &state) {
        tokens_.clear();
        state = highlightLine(line, state);
        return tokens_;
    }

protected:
    void applyFormat(int offset, int length, const KSyntaxHighlighting::Format &format) override {
        if (length <= 0) return;
        const auto spec = styleForTextStyle(format.textStyle(), dark_);
        if (spec.cssClass.isEmpty()) return;
        const auto &th = theme();
        tokens_.append({offset, length, spec.cssClass, spec.color,
                        format.isBold(th), format.isItalic(th)});
    }

private:
    bool dark_ = false;
    QList<CodeSyntaxHighlighter::Token> tokens_;
};
} // namespace

KSyntaxHighlighting::Repository &CodeSyntaxHighlighter::repository() {
    vte::VTextEditor::addSyntaxCustomSearchPaths({QStringLiteral(":/demo/data")});
    return *vte::VTextEditor::syntaxRepository();
}

bool CodeSyntaxHighlighter::isPlainLanguage(const QString &language) {
    const auto normalized = normalizedLanguage(language);
    return normalized.isEmpty() || normalized == "text" || normalized == "plain"
        || normalized == "plaintext" || normalized == "txt";
}

bool CodeSyntaxHighlighter::supportsLanguage(const QString &language) {
    return isPlainLanguage(language) || definitionForLanguage(language).isValid();
}

QList<QList<CodeSyntaxHighlighter::Token>> CodeSyntaxHighlighter::highlightLines(const QString &code, const QString &language, bool dark) {
    const auto lines = code.split('\n');
    QList<QList<Token>> result;
    result.reserve(lines.size());
    const auto def = definitionForLanguage(language);
    if (!def.isValid()) {
        result.resize(lines.size());
        return result;
    }
    LineCollector collector(dark);
    auto &repo = CodeSyntaxHighlighter::repository();
    collector.setTheme(repo.defaultTheme(dark ? KSyntaxHighlighting::Repository::DarkTheme
                                              : KSyntaxHighlighting::Repository::LightTheme));
    collector.setDefinition(def);
    KSyntaxHighlighting::State state;
    for (const auto &line : lines) {
        result.append(collector.collectLine(line, state));
    }
    return result;
}
