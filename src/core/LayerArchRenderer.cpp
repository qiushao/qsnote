#include "LayerArchRenderer.h"
#include <QBuffer>
#include <QColor>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QHash>
#include <QPainter>
#include <QPen>
#include <QPolygonF>
#include <QRegularExpression>
#include <QSet>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace {
constexpr qreal kGap = 16.0;
constexpr qreal kMinNodeWidth = 112.0;
constexpr qreal kTitleLineHeight = 20.0;
constexpr qreal kSubtitleLineHeight = 18.0;
constexpr qint64 kMaxSafeInteger = 9007199254740991LL;

enum class NodeKind { Block, Row, Node, Connector };

struct Attributes {
    QString color;
    QString fill;
    QString border;
    QString label;
    qint64 cols = 0;
    qint64 span = 0;
    bool stack = false;
    QStringList order;
};

struct ArchNode {
    NodeKind kind = NodeKind::Node;
    QString title;
    QString subtitle;
    Attributes attrs;
    int parent = -1;
    QList<int> children;
    int line = 0;
};

struct LayoutBox {
    qreal width = 0.0;
    qreal height = 0.0;
    qreal relX = 0.0;
    qreal relY = 0.0;
    qreal absX = 0.0;
    qreal absY = 0.0;
    QString color;
    QString fill;
    QString border;
    QColor surface;
    QColor ink;
    bool fillNone = false;
    QStringList titleLines;
    QStringList subtitleLines;
};

const QHash<QString, QColor> &namedColors() {
    static const QHash<QString, QColor> table = {
        {QStringLiteral("blue"), QColor(QStringLiteral("#B5D4F4"))},
        {QStringLiteral("mint"), QColor(QStringLiteral("#E1F5EE"))},
        {QStringLiteral("purple"), QColor(QStringLiteral("#CECBF6"))},
        {QStringLiteral("orange"), QColor(QStringLiteral("#FAEEDA"))},
        {QStringLiteral("slate"), QColor(QStringLiteral("#D3DCE8"))},
        {QStringLiteral("gray"), QColor(QStringLiteral("#F1EFE8"))},
        {QStringLiteral("green"), QColor(QStringLiteral("#C8E6C9"))},
        {QStringLiteral("pink"), QColor(QStringLiteral("#F5DCE6"))},
        {QStringLiteral("yellow"), QColor(QStringLiteral("#FFF1BF"))},
    };
    return table;
}

QString formatError(int line, const QString &code, const QString &message) {
    return QStringLiteral("layer-arch %1 (line %2): %3").arg(code).arg(line).arg(message);
}

QString trimEnd(const QString &value) {
    qsizetype end = value.size();
    while (end > 0 && value.at(end - 1).isSpace()) --end;
    return value.left(end);
}

QString trimStart(const QString &value) {
    qsizetype start = 0;
    while (start < value.size() && value.at(start).isSpace()) ++start;
    return value.mid(start);
}

QString unescape(const QString &text) {
    QString out;
    out.reserve(text.size());
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text.at(i) == QLatin1Char('\\') && i + 1 < text.size()) {
            const QChar next = text.at(i + 1);
            if (next == QLatin1Char('|') || next == QLatin1Char('@') || next == QLatin1Char('\\')) {
                out.append(next);
                ++i;
                continue;
            }
        }
        out.append(text.at(i));
    }
    return out;
}

bool parseAttributes(QString text, int line, QString &outText, Attributes &attrs, QString &error) {
    static const QRegularExpression attrRe(R"re((?:^|\s)@([A-Za-z][\w-]*)(?:\(([^()]*)\)|([^\s()]*))$)re");
    static const QRegularExpression malformedRe(R"re((?:^|\s)@[A-Za-z][\w-]*\((?:\S*|[^()]*)$)re");
    static const QRegularExpression hexRe(R"re(^#[0-9a-fA-F]{6}$)re");
    static const QRegularExpression posIntRe(R"re(^[1-9]\d*$)re");
    static const QSet<QString> supported = {
        QStringLiteral("color"), QStringLiteral("fill"), QStringLiteral("border"),
        QStringLiteral("cols"), QStringLiteral("stack"), QStringLiteral("span"), QStringLiteral("label")
    };
    static const QSet<QString> validFill = {QStringLiteral("soft"), QStringLiteral("solid"), QStringLiteral("none")};
    static const QSet<QString> validBorder = {QStringLiteral("solid"), QStringLiteral("dashed"), QStringLiteral("none")};
    static const QSet<QString> validLabel = {
        QStringLiteral("left"), QStringLiteral("center"), QStringLiteral("right"),
        QStringLiteral("hide"), QStringLiteral("show")
    };

    QSet<QString> seen;
    while (true) {
        const auto match = attrRe.match(text);
        if (!match.hasMatch()) break;
        const QString name = match.captured(1);
        const bool hasParens = match.capturedStart(2) >= 0;
        const QString value = match.captured(2);
        const QString suffix = match.captured(3);
        if (seen.contains(name)) {
            error = formatError(line, QStringLiteral("E008"), QStringLiteral("Duplicate @") + name);
            return false;
        }
        if (!supported.contains(name)) {
            error = formatError(line, QStringLiteral("E008"),
                                QStringLiteral("Unsupported @%1; use @color, @fill, @border, @cols, @stack, @span or @label").arg(name));
            return false;
        }
        seen.insert(name);
        attrs.order.append(name);
        if (name == QLatin1String("stack")) {
            if (hasParens || !suffix.isEmpty()) {
                error = formatError(line, QStringLiteral("E008"), QStringLiteral("Use @stack without arguments"));
                return false;
            }
            attrs.stack = true;
        } else {
            if (!hasParens || !suffix.isEmpty()) {
                error = formatError(line, QStringLiteral("E008"), QStringLiteral("Use @%1(value)").arg(name));
                return false;
            }
            if (name == QLatin1String("color")) {
                if (!namedColors().contains(value) && !hexRe.match(value).hasMatch()) {
                    error = formatError(line, QStringLiteral("E004"), QStringLiteral("Color must be a predefined name or #RRGGBB"));
                    return false;
                }
                attrs.color = value;
            } else if (name == QLatin1String("fill")) {
                if (!validFill.contains(value)) {
                    error = formatError(line, QStringLiteral("E008"), QStringLiteral("Invalid @fill(%1)").arg(value));
                    return false;
                }
                attrs.fill = value;
            } else if (name == QLatin1String("border")) {
                if (!validBorder.contains(value)) {
                    error = formatError(line, QStringLiteral("E008"), QStringLiteral("Invalid @border(%1)").arg(value));
                    return false;
                }
                attrs.border = value;
            } else if (name == QLatin1String("label")) {
                if (!validLabel.contains(value)) {
                    error = formatError(line, QStringLiteral("E008"), QStringLiteral("Invalid @label(%1)").arg(value));
                    return false;
                }
                attrs.label = value;
            } else if (name == QLatin1String("cols") || name == QLatin1String("span")) {
                bool ok = false;
                const qint64 num = posIntRe.match(value).hasMatch() ? value.toLongLong(&ok) : 0;
                if (!ok || num <= 0 || num > kMaxSafeInteger) {
                    error = formatError(line, QStringLiteral("E006"), QStringLiteral("@%1 requires a positive integer").arg(name));
                    return false;
                }
                if (name == QLatin1String("cols")) attrs.cols = num;
                else attrs.span = num;
            }
        }
        text = trimEnd(text.left(match.capturedStart()));
    }
    if (malformedRe.match(text).hasMatch()) {
        error = formatError(line, QStringLiteral("E008"), QStringLiteral("Malformed trailing attribute; use @name(value)"));
        return false;
    }
    if (attrs.stack && attrs.cols > 0) {
        error = formatError(line, QStringLiteral("E005"), QStringLiteral("@stack and @cols cannot be combined"));
        return false;
    }
    outText = text.trimmed();
    return true;
}

bool parseElement(NodeKind kind, const QString &text, int line, ArchNode &node, QString &error) {
    QString title;
    if (!parseAttributes(text, line, title, node.attrs, error)) return false;
    QString subtitle;
    if (kind == NodeKind::Node) {
        for (qsizetype i = 0; i < title.size(); ++i) {
            if (title.at(i) == QLatin1Char('\\') && i + 1 < title.size()) {
                const QChar next = title.at(i + 1);
                if (next == QLatin1Char('|') || next == QLatin1Char('@') || next == QLatin1Char('\\')) {
                    ++i;
                    continue;
                }
            }
            if (title.at(i) != QLatin1Char('|')) continue;
            subtitle = title.mid(i + 1).trimmed();
            title = title.left(i).trimmed();
            break;
        }
    }
    if (title.isEmpty()) {
        error = formatError(line, QStringLiteral("E009"), QStringLiteral("Missing title"));
        return false;
    }
    node.kind = kind;
    node.title = unescape(title);
    node.subtitle = unescape(subtitle);
    node.line = line;
    return true;
}

QColor mixColor(const QColor &base, const QColor &background, qreal ratio) {
    const auto blend = [ratio](int a, int b) {
        return qBound(0, qRound(static_cast<qreal>(a) * ratio + static_cast<qreal>(b) * (1.0 - ratio)), 255);
    };
    return {blend(base.red(), background.red()),
            blend(base.green(), background.green()),
            blend(base.blue(), background.blue())};
}

QColor inkColor(const QColor &background) {
    const auto linear = [](int channel) {
        const qreal v = static_cast<qreal>(channel) / 255.0;
        return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    };
    const qreal luminance = linear(background.red()) * 0.2126
        + linear(background.green()) * 0.7152
        + linear(background.blue()) * 0.0722;
    return luminance > 0.179 ? QColor(Qt::black) : QColor(Qt::white);
}

QFont makeUiFont(int pixelSize, QFont::Weight weight) {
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

QStringList wrapText(const QString &text, qreal width, const QFont &font) {
    if (text.isEmpty()) return {};
    const QFontMetricsF metrics(font);
    const auto measure = [&metrics](const QString &value) { return metrics.horizontalAdvance(value); };
    static const QRegularExpression tokenRe(R"re(\s+|[^\s]+)re");
    QStringList lines;
    QString line;
    auto it = tokenRe.globalMatch(text);
    while (it.hasNext()) {
        const QString token = it.next().captured(0);
        if (measure(line + token) <= width) {
            line += token;
            continue;
        }
        if (!line.trimmed().isEmpty()) lines.append(trimEnd(line));
        line.clear();
        const QString trimmed = trimStart(token);
        for (qsizetype i = 0; i < trimmed.size(); ++i) {
            QString ch = trimmed.mid(i, 1);
            if (trimmed.at(i).isHighSurrogate() && i + 1 < trimmed.size() && trimmed.at(i + 1).isLowSurrogate()) {
                ch = trimmed.mid(i, 2);
                ++i;
            }
            if (!line.isEmpty() && measure(line + ch) > width) {
                lines.append(line);
                line.clear();
            }
            line += ch;
        }
    }
    if (!line.trimmed().isEmpty()) lines.append(trimEnd(line));
    return lines;
}

qreal nodePadding(const ArchNode &node) {
    return !node.children.isEmpty() && node.attrs.border == QLatin1String("none") ? 0.0 : 16.0;
}

int columnCount(const QList<ArchNode> &nodes, int index) {
    const auto &node = nodes.at(index);
    if (!node.children.isEmpty() && nodes.at(node.children.first()).kind == NodeKind::Row) return 1;
    if (node.attrs.cols > 0) return static_cast<int>(qMin(node.attrs.cols, static_cast<qint64>(10000)));
    if (node.attrs.stack) return 1;
    return qMax(1, static_cast<int>(node.children.size()));
}

QString kindName(NodeKind kind) {
    switch (kind) {
    case NodeKind::Block: return QStringLiteral("block");
    case NodeKind::Row: return QStringLiteral("row");
    case NodeKind::Node: return QStringLiteral("node");
    case NodeKind::Connector: return QStringLiteral("connector");
    }
    return {};
}
} // namespace

LayerArchRenderer::Result LayerArchRenderer::render(const QString &source, qreal availableWidth, qreal scale, qreal zoom, bool encodePng) {
    Result out;
    QString theme = QStringLiteral("azure");
    QString globalColor;
    QSet<QString> metadata;
    QList<ArchNode> nodes;
    QList<int> topChildren;

    int currentBlock = -1;
    int currentRow = -1;
    int currentConnector = -1;
    QList<int> stack;

    QString normalized = source;
    normalized.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    normalized.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    const QStringList lines = normalized.split(QLatin1Char('\n'));

    static const QRegularExpression metaRe(R"re(^@(title|desc|theme)\s+(.+)$)re");
    static const QRegularExpression headingRe(R"re(^(#{1,2})(?:\s+(.*))?$)re");
    static const QRegularExpression listRe(R"re(^-(?:\s+(.*))?$)re");
    static const QRegularExpression legacyArrowRe(R"re(^[.=-]+>)re");

    for (qsizetype idx = 0; idx < lines.size(); ++idx) {
        const int line = static_cast<int>(idx + 1);
        const QString &raw = lines.at(idx);
        const QString text = raw.trimmed();
        if (text.isEmpty()) continue;

        qsizetype indentLen = 0;
        while (indentLen < raw.size() && raw.at(indentLen).isSpace()) {
            if (raw.at(indentLen) != QLatin1Char(' ')) {
                out.error = formatError(line, QStringLiteral("E003"), QStringLiteral("Indent with two spaces per list level, without tabs"));
                return out;
            }
            ++indentLen;
        }

        if (text.startsWith(QLatin1Char('@'))) {
            if (!topChildren.isEmpty() || indentLen > 0) {
                out.error = formatError(line, QStringLiteral("E008"), QStringLiteral("Metadata must precede the first # block"));
                return out;
            }
            const auto meta = metaRe.match(text);
            if (meta.hasMatch()) {
                const QString name = meta.captured(1);
                const QString value = meta.captured(2);
                if (metadata.contains(name)) {
                    out.error = formatError(line, QStringLiteral("E008"), QStringLiteral("Duplicate @") + name);
                    return out;
                }
                if (name == QLatin1String("theme")
                    && value != QLatin1String("azure") && value != QLatin1String("light") && value != QLatin1String("dark")) {
                    out.error = formatError(line, QStringLiteral("E008"), QStringLiteral("Theme must be azure, light or dark"));
                    return out;
                }
                metadata.insert(name);
                if (name == QLatin1String("theme")) theme = value;
            } else {
                QString parsedText;
                Attributes parsedAttrs;
                if (!parseAttributes(text, line, parsedText, parsedAttrs, out.error)) return out;
                if (!parsedText.isEmpty() || parsedAttrs.order.size() != 1 || parsedAttrs.color.isEmpty()) {
                    out.error = formatError(line, QStringLiteral("E008"), QStringLiteral("Only @color is a global style attribute"));
                    return out;
                }
                if (metadata.contains(QStringLiteral("color"))) {
                    out.error = formatError(line, QStringLiteral("E008"), QStringLiteral("Duplicate global @color"));
                    return out;
                }
                metadata.insert(QStringLiteral("color"));
                globalColor = parsedAttrs.color;
            }
            continue;
        }

        if (text == QLatin1String("-->")) {
            if (indentLen > 0 || currentBlock < 0 || currentConnector >= 0) {
                out.error = formatError(line, QStringLiteral("E007"), QStringLiteral("--> must be between two adjacent # blocks"));
                return out;
            }
            ArchNode conn;
            conn.kind = NodeKind::Connector;
            conn.line = line;
            const int nodeIdx = static_cast<int>(nodes.size());
            nodes.append(conn);
            topChildren.append(nodeIdx);
            currentConnector = nodeIdx;
            currentBlock = -1;
            currentRow = -1;
            stack.clear();
            continue;
        }

        const auto heading = headingRe.match(text);
        if (heading.hasMatch()) {
            if (indentLen > 0) {
                out.error = formatError(line, QStringLiteral("E003"), QStringLiteral("Headings must not be indented"));
                return out;
            }
            const NodeKind kind = heading.captured(1).size() == 1 ? NodeKind::Block : NodeKind::Row;
            ArchNode node;
            if (!parseElement(kind, heading.captured(2), line, node, out.error)) return out;
            if (kind == NodeKind::Block) {
                const int nodeIdx = static_cast<int>(nodes.size());
                nodes.append(node);
                topChildren.append(nodeIdx);
                currentBlock = nodeIdx;
                currentRow = -1;
                currentConnector = -1;
            } else {
                if (currentBlock < 0) {
                    out.error = formatError(line, QStringLiteral("E001"), QStringLiteral("## requires a preceding # block"));
                    return out;
                }
                const auto &blockChildren = nodes.at(currentBlock).children;
                const bool hasDirectNode = std::any_of(blockChildren.cbegin(), blockChildren.cend(), [&](int childIdx) {
                    return nodes.at(childIdx).kind == NodeKind::Node;
                });
                if (hasDirectNode) {
                    out.error = formatError(line, QStringLiteral("E002"), QStringLiteral("Move direct list items into a ## row; do not mix - and ##"));
                    return out;
                }
                node.parent = currentBlock;
                const int nodeIdx = static_cast<int>(nodes.size());
                nodes.append(node);
                nodes[currentBlock].children.append(nodeIdx);
                currentRow = nodeIdx;
            }
            stack.clear();
            continue;
        }

        const auto item = listRe.match(text);
        if (item.hasMatch()) {
            if (currentBlock < 0) {
                out.error = formatError(line, currentConnector >= 0 ? QStringLiteral("E007") : QStringLiteral("E001"),
                                        QStringLiteral("List items require a # block; after --> start a new # block"));
                return out;
            }
            if ((indentLen % 2) != 0 || (indentLen / 2) > stack.size()) {
                out.error = formatError(line, QStringLiteral("E003"), QStringLiteral("Each child list must be indented by exactly two more spaces"));
                return out;
            }
            const qsizetype depth = indentLen / 2;
            const int parentIdx = depth > 0 ? stack.at(depth - 1) : (currentRow >= 0 ? currentRow : currentBlock);
            ArchNode node;
            if (!parseElement(NodeKind::Node, item.captured(1), line, node, out.error)) return out;
            node.parent = parentIdx;
            const int nodeIdx = static_cast<int>(nodes.size());
            nodes.append(node);
            nodes[parentIdx].children.append(nodeIdx);
            stack.resize(depth);
            stack.append(nodeIdx);
            continue;
        }

        out.error = formatError(line, legacyArrowRe.match(text).hasMatch() ? QStringLiteral("E007") : QStringLiteral("E008"),
                                QStringLiteral("Expected #, ##, - or a standalone -->; legacy syntax is not supported"));
        return out;
    }

    if (currentConnector >= 0) {
        out.error = formatError(nodes.at(currentConnector).line, QStringLiteral("E007"), QStringLiteral("--> requires a following # block"));
        return out;
    }
    if (topChildren.isEmpty()) {
        out.error = formatError(1, QStringLiteral("E009"), QStringLiteral("Expected a # block with at least one component"));
        return out;
    }

    // Iterative pre-order validation (node creation order matches depth-first pre-order).
    for (int i = 0; i < nodes.size(); ++i) {
        const auto &node = nodes.at(i);
        if (node.kind == NodeKind::Connector) continue;
        if (node.kind != NodeKind::Node && node.children.isEmpty()) {
            out.error = formatError(node.line, QStringLiteral("E009"), QStringLiteral("Block or row requires at least one child"));
            return out;
        }
        QSet<QString> allowed = {QStringLiteral("color"), QStringLiteral("fill"), QStringLiteral("border")};
        if (node.kind == NodeKind::Row || (node.kind == NodeKind::Node && !node.children.isEmpty())) {
            allowed.insert(QStringLiteral("cols"));
            allowed.insert(QStringLiteral("stack"));
            allowed.insert(QStringLiteral("label"));
        }
        if (node.kind == NodeKind::Block) allowed.insert(QStringLiteral("label"));
        if (node.kind == NodeKind::Node) allowed.insert(QStringLiteral("span"));
        for (const auto &attrName : node.attrs.order) {
            if (!allowed.contains(attrName)) {
                out.error = formatError(node.line, QStringLiteral("E008"),
                                        QStringLiteral("@%1 is not valid on this %2").arg(attrName, kindName(node.kind)));
                return out;
            }
        }
        if (node.attrs.span > 0) {
            const qint64 parentCols = node.parent >= 0 ? nodes.at(node.parent).attrs.cols : 0;
            if (parentCols <= 0 || node.attrs.span > parentCols) {
                out.error = formatError(node.line, QStringLiteral("E006"),
                                        QStringLiteral("@span requires an explicit @cols on the direct parent and cannot exceed it"));
                return out;
            }
        }
    }

    // Bottom-up minimumWidth pass.
    QList<qreal> minWidths(nodes.size(), kMinNodeWidth);
    for (int i = static_cast<int>(nodes.size()) - 1; i >= 0; --i) {
        const auto &node = nodes.at(i);
        if (node.kind == NodeKind::Connector || node.children.isEmpty()) continue;
        const int units = columnCount(nodes, i);
        qreal maxUnitPlusGap = 0.0;
        for (int childIdx : node.children) {
            const qreal span = static_cast<qreal>(qMax<qint64>(1, nodes.at(childIdx).attrs.span));
            maxUnitPlusGap = qMax(maxUnitPlusGap, (minWidths.at(childIdx) + kGap) / span);
        }
        const qreal unitWidth = maxUnitPlusGap - kGap;
        const qreal computed = units * (unitWidth + kGap) - kGap + 2.0 * nodePadding(node);
        minWidths[i] = qMax(kMinNodeWidth, computed);
    }

    const QColor background = theme == QLatin1String("light") ? QColor(QStringLiteral("#ffffff"))
        : (theme == QLatin1String("dark") ? QColor(QStringLiteral("#101827")) : QColor(QStringLiteral("#fbfbf8")));
    const bool dark = theme == QLatin1String("dark");

    qreal totalWidth = (std::isfinite(availableWidth) && availableWidth > 0.0) ? availableWidth : 680.0;
    for (int idx : topChildren) {
        if (nodes.at(idx).kind == NodeKind::Block) {
            totalWidth = qMax(totalWidth, minWidths.at(idx) + 48.0);
        }
    }

    // CSS font-weight: 600 maps to Bold when a CJK family only provides Regular and Bold.
    const QFont titleFont = makeUiFont(14, QFont::Bold);
    const QFont subtitleFont = makeUiFont(12, QFont::Normal);

    // Top-down pass: resolve widths, inherited styles, colors, and wrapped text.
    QList<LayoutBox> boxes(nodes.size());
    for (int i = 0; i < nodes.size(); ++i) {
        const auto &node = nodes.at(i);
        if (node.kind == NodeKind::Connector) continue;
        auto &box = boxes[i];
        const bool card = node.kind == NodeKind::Node;
        const QString inheritedColor = node.parent >= 0 ? boxes.at(node.parent).color
                                                        : (globalColor.isEmpty() ? QStringLiteral("blue") : globalColor);
        const QString inheritedFill = node.parent >= 0 ? boxes.at(node.parent).fill : QStringLiteral("solid");
        const QColor parentSurface = node.parent >= 0 ? boxes.at(node.parent).surface : background;

        if (node.kind == NodeKind::Block) {
            box.width = totalWidth - 48.0;
        }
        box.color = node.attrs.color.isEmpty() ? inheritedColor : node.attrs.color;
        box.fill = node.attrs.fill.isEmpty() ? inheritedFill : node.attrs.fill;
        box.border = node.attrs.border.isEmpty() ? QStringLiteral("solid") : node.attrs.border;

        const bool isNamed = namedColors().contains(box.color);
        QColor base = isNamed ? namedColors().value(box.color) : QColor(box.color);
        if (dark && isNamed) base = mixColor(base, QColor(QStringLiteral("#101827")), 0.32);
        box.surface = (!card || box.fill == QLatin1String("soft")) ? mixColor(base, parentSurface, 0.35)
            : (box.fill == QLatin1String("none") ? parentSurface : base);
        box.ink = inkColor(box.surface);
        box.fillNone = card && box.fill == QLatin1String("none");

        const qreal padding = nodePadding(node);
        const bool visible = node.attrs.label != QLatin1String("hide");
        if (visible) {
            box.titleLines = wrapText(node.title, box.width - 2.0 * padding, titleFont);
            box.subtitleLines = wrapText(node.subtitle, box.width - 2.0 * padding, subtitleFont);
        }

        if (!node.children.isEmpty()) {
            const int cols = columnCount(nodes, i);
            const qreal unit = (box.width - 2.0 * padding - kGap * (cols - 1)) / static_cast<qreal>(cols);
            for (int childIdx : node.children) {
                const qreal span = static_cast<qreal>(qMax<qint64>(1, nodes.at(childIdx).attrs.span));
                boxes[childIdx].width = unit * span + kGap * (span - 1.0);
            }
        }
    }

    // Bottom-up pass: grid placement, sibling row height stretching, and box heights.
    for (int i = static_cast<int>(nodes.size()) - 1; i >= 0; --i) {
        const auto &node = nodes.at(i);
        if (node.kind == NodeKind::Connector) continue;
        auto &box = boxes[i];
        const qreal padding = nodePadding(node);
        const qreal textHeight = static_cast<qreal>(box.titleLines.size()) * kTitleLineHeight
            + static_cast<qreal>(box.subtitleLines.size()) * kSubtitleLineHeight;
        qreal y = padding + textHeight + ((textHeight > 0.0 && !node.children.isEmpty()) ? 10.0 : 0.0);

        const int cols = columnCount(nodes, i);
        const qreal unit = (box.width - 2.0 * padding - kGap * (cols - 1)) / static_cast<qreal>(cols);
        int column = 0;
        qreal rowHeight = 0.0;
        QList<QPair<qreal, QList<int>>> rows;

        for (int childIdx : node.children) {
            const int span = static_cast<int>(qMax<qint64>(1, nodes.at(childIdx).attrs.span));
            if (column + span > cols) {
                y += rowHeight + kGap;
                rowHeight = 0.0;
                column = 0;
            }
            if (rows.isEmpty() || rows.last().first != y) rows.emplaceBack(y, QList<int>{});
            rows.last().second.append(childIdx);
            boxes[childIdx].relX = padding + static_cast<qreal>(column) * (unit + kGap);
            boxes[childIdx].relY = y;
            column += span;
            rowHeight = qMax(rowHeight, boxes.at(childIdx).height);
        }
        for (const auto &row : rows) {
            qreal maxH = 0.0;
            for (int childIdx : row.second) maxH = qMax(maxH, boxes.at(childIdx).height);
            for (int childIdx : row.second) boxes[childIdx].height = maxH;
        }
        const bool card = node.kind == NodeKind::Node;
        box.height = qMax(card ? 52.0 : 0.0, y + rowHeight + padding);
    }

    // Place top-level blocks and connectors vertically.
    QList<qreal> connectorYs;
    qreal y = 24.0;
    bool connected = false;
    bool previous = false;
    for (int idx : topChildren) {
        if (nodes.at(idx).kind == NodeKind::Connector) {
            connected = true;
            continue;
        }
        if (previous) {
            if (connected) connectorYs.append(y);
            y += connected ? 32.0 : kGap;
        }
        boxes[idx].absX = 24.0;
        boxes[idx].absY = y;
        y += boxes.at(idx).height;
        previous = true;
        connected = false;
    }
    const qreal totalHeight = std::ceil(y + 24.0);

    for (int i = 0; i < nodes.size(); ++i) {
        if (nodes.at(i).kind == NodeKind::Connector || nodes.at(i).parent < 0) continue;
        const int p = nodes.at(i).parent;
        boxes[i].absX = boxes.at(p).absX + boxes.at(i).relX;
        boxes[i].absY = boxes.at(p).absY + boxes.at(i).relY;
    }

    const QSize logical(qMax(1, qCeil(totalWidth * zoom)), qMax(1, qCeil(totalHeight * zoom)));
    const QSize pixels(qMax(1, qCeil(static_cast<qreal>(logical.width()) * scale)),
                       qMax(1, qCeil(static_cast<qreal>(logical.height()) * scale)));
    QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);

    QPainter painter(&image);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
    painter.scale(static_cast<qreal>(pixels.width()) / totalWidth, static_cast<qreal>(pixels.height()) / totalHeight);
    painter.fillRect(QRectF(0.0, 0.0, totalWidth, totalHeight), background);

    // Paint connectors between top-level blocks with smooth rounded strokes and crisp chevron heads.
    const QColor bgInk = inkColor(background);
    for (qreal cy : connectorYs) {
        painter.setPen(QPen(bgInk, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawLine(QPointF(totalWidth / 2.0, cy), QPointF(totalWidth / 2.0, cy + 28.5));
        painter.setPen(Qt::NoPen);
        painter.setBrush(bgInk);
        const QPolygonF head{
            QPointF(totalWidth / 2.0, cy + 30.0),
            QPointF(totalWidth / 2.0 - 4.2, cy + 22.0),
            QPointF(totalWidth / 2.0, cy + 24.0),
            QPointF(totalWidth / 2.0 + 4.2, cy + 22.0),
        };
        painter.drawPolygon(head);
    }

    const QFontMetricsF titleMetrics(titleFont);
    const QFontMetricsF subtitleMetrics(subtitleFont);

    // Paint boxes in pre-order (parents before children).
    for (int i = 0; i < nodes.size(); ++i) {
        const auto &node = nodes.at(i);
        if (node.kind == NodeKind::Connector) continue;
        const auto &box = boxes.at(i);
        const QRectF cardRect(box.absX, box.absY, box.width, box.height);

        // Subtle soft shadow under leaf cards for gentle depth.
        if (node.kind == NodeKind::Node && !box.fillNone) {
            painter.save();
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(15, 23, 42, 12));
            painter.drawRoundedRect(cardRect.translated(0.0, 2.0), 8.0, 8.0);
            painter.restore();
        }

        if (box.border == QLatin1String("none")) {
            painter.setPen(Qt::NoPen);
        } else {
            QPen pen(mixColor(box.surface, box.ink, 0.55), 1.15, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
            if (box.border == QLatin1String("dashed")) {
                pen.setDashPattern({5.0, 4.0});
            }
            painter.setPen(pen);
        }
        painter.setBrush(box.fillNone ? Qt::NoBrush : QBrush(box.surface));
        painter.drawRoundedRect(cardRect, 8.0, 8.0);

        const qreal textHeight = static_cast<qreal>(box.titleLines.size()) * kTitleLineHeight
            + static_cast<qreal>(box.subtitleLines.size()) * kSubtitleLineHeight;
        const qreal padding = nodePadding(node);
        qreal textY = box.absY + (!node.children.isEmpty() ? padding : (box.height - textHeight) / 2.0);
        painter.setPen(box.ink);

        auto drawLines = [&](const QStringList &lineList, const QFont &font, const QFontMetricsF &metrics, qreal lineHeight) {
            painter.setFont(font);
            for (const auto &lineText : lineList) {
                const qreal advance = metrics.horizontalAdvance(lineText);
                qreal x = box.absX + (box.width - advance) / 2.0;
                if (node.attrs.label == QLatin1String("left")) {
                    x = box.absX + padding;
                } else if (node.attrs.label == QLatin1String("right")) {
                    x = box.absX + box.width - padding - advance;
                }
                const qreal baseline = textY + (lineHeight + metrics.ascent() - metrics.descent()) / 2.0;
                painter.drawText(QPointF(x, baseline), lineText);
                textY += lineHeight;
            }
        };
        drawLines(box.titleLines, titleFont, titleMetrics, kTitleLineHeight);
        drawLines(box.subtitleLines, subtitleFont, subtitleMetrics, kSubtitleLineHeight);
    }
    painter.end();

    if (encodePng) {
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        if (!image.save(&buffer, "PNG")) {
            out.error = QStringLiteral("Failed to encode LayerArch PNG");
            return out;
        }
        out.png = png;
    }
    out.image = image;
    out.logicalSize = logical;
    out.naturalSize = QSizeF(totalWidth, totalHeight);
    return out;
}
