#include "ksyntaxhighlighterwrapper.h"

#include <FoldingRegion>
#include <Format>
#include <Repository>

using namespace vte;

KSyntaxHighlighting::Repository *KSyntaxHighlighterWrapper::s_repository = nullptr;

QList<KSyntaxHighlighting::Definition>
KSyntaxHighlighterWrapper::definitionsForFileName(const QString &p_fileName) {
  // TODO: We should be able to override the mappings by config.
  auto definitions = repository()->definitionsForFileName(p_fileName).toList();
  return definitions;
}

KSyntaxHighlighting::Definition
KSyntaxHighlighterWrapper::definitionForSyntax(const QString &p_syntax) {
  const auto normalized = p_syntax.trimmed().toLower();
  if (normalized.isEmpty()) {
    return definitionForFileName(QStringLiteral("vnotex"));
  }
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
  auto *repo = repository();
  const auto mapped = aliases.value(normalized);
  if (!mapped.isEmpty()) {
    auto def = repo->definitionForName(mapped);
    if (def.isValid()) {
      return def;
    }
  }
  auto def = repo->definitionForName(p_syntax.trimmed());
  if (def.isValid()) {
    return def;
  }
  def = definitionForFileName(QStringLiteral("vnotex.") + normalized);
  if (def.isValid()) {
    return def;
  }
  def = definitionForFileName(p_syntax.trimmed());
  if (def.isValid()) {
    return def;
  }
  const auto allDefs = repo->definitions();
  for (const auto &candidate : allDefs) {
    if (candidate.name().compare(normalized, Qt::CaseInsensitive) == 0) {
      return candidate;
    }
  }
  return KSyntaxHighlighting::Definition();
}

KSyntaxHighlighting::Definition
KSyntaxHighlighterWrapper::definitionForFileName(const QString &p_fileName) {
  auto defs = definitionsForFileName(p_fileName);
  if (defs.isEmpty()) {
    return KSyntaxHighlighting::Definition();
  } else {
    return defs.at(0);
  }
}

KSyntaxHighlighterWrapper::KSyntaxHighlighterWrapper(ApplyFormatFunc p_applyFormatFunc,
                                                     ApplyFoldingFunc p_applyFoldingFunc,
                                                     QObject *p_parent)
    : QObject(p_parent), m_applyFormatFunc(p_applyFormatFunc),
      m_applyFoldingFunc(p_applyFoldingFunc) {
  Q_ASSERT(m_applyFormatFunc && m_applyFoldingFunc);
}

void KSyntaxHighlighterWrapper::Initialize(const QStringList &p_customDefinitionPaths) {
  if (!s_repository) {
    s_repository = new KSyntaxHighlighting::Repository();
  }
  const auto existing = s_repository->customSearchPaths();
  for (const auto &defPath : p_customDefinitionPaths) {
    if (!existing.contains(defPath)) {
      s_repository->addCustomSearchPath(defPath);
    }
  }
}

KSyntaxHighlighting::Repository *KSyntaxHighlighterWrapper::repository() {
  Q_ASSERT(s_repository);
  return s_repository;
}

void KSyntaxHighlighterWrapper::applyFormat(int p_offset, int p_length,
                                            const KSyntaxHighlighting::Format &p_format) {
  m_applyFormatFunc(p_offset, p_length, p_format);
}

void KSyntaxHighlighterWrapper::applyFolding(int p_offset, int p_length,
                                             KSyntaxHighlighting::FoldingRegion p_region) {
  m_applyFoldingFunc(p_offset, p_length, p_region);
}

QTextCharFormat
KSyntaxHighlighterWrapper::toTextCharFormat(const KSyntaxHighlighting::Theme &p_theme,
                                            const KSyntaxHighlighting::Format &p_format) {
  QTextCharFormat tf;

  // WARNING: We need to always set the foreground color to avoid palette
  // issues. Otherwise, we will get some block's layout rect to 0x0.
  tf.setForeground(p_format.textColor(p_theme));

  if (p_format.hasBackgroundColor(p_theme)) {
    tf.setBackground(p_format.backgroundColor(p_theme));
  }
  if (p_format.isBold(p_theme)) {
    tf.setFontWeight(QFont::Bold);
  }
  if (p_format.isItalic(p_theme)) {
    tf.setFontItalic(true);
  }
  if (p_format.isUnderline(p_theme)) {
    tf.setFontUnderline(true);
  }
  if (p_format.isStrikeThrough(p_theme)) {
    tf.setFontStrikeOut(true);
  }

  return tf;
}
