#ifndef TEXTDOCUMENTLAYOUTDATA_H
#define TEXTDOCUMENTLAYOUTDATA_H

#include <QColor>
#include <QPointF>
#include <QRectF>
#include <QSharedPointer>
#include <QString>
#include <QTextLayout>

#include <vtextedit/textblockdata.h>

namespace vte {
// Denote the start and end position of a marker line.
struct Marker {
  QPointF m_start;
  QPointF m_end;
};

// How to draw a preview image.
struct ImagePaintData {
  // The rect to draw the image.
  QRectF m_rect;

  // Name of the image.
  QString m_name;

  // Forced background if valid.
  QColor m_backgroundColor;

  bool isValid() const { return !m_name.isEmpty(); }

  bool hasForcedBackground() const { return m_backgroundColor.isValid(); }
};

// Geometry reserved for one interactive preview widget.
struct WidgetPaintData {
  // Stable identity assigned by InteractivePreviewHost.
  quint64 m_id = 0;

  // The reserved rect. X is relative to the content origin and Y is the offset
  // within this block.
  QRectF m_rect;
};

enum class ConcealKind {
  Ellipsis,
  Syntax,
  Bullet,
  TaskUnchecked,
  TaskChecked,
  QuotePrefix,
  ReplaceText,
  InlineImage
};

// Validated source coordinates, independent of cached layout geometry.
struct ConcealedRange {
  bool operator==(const ConcealedRange &p_other) const {
    return m_start == p_other.m_start && m_end == p_other.m_end &&
           m_kind == p_other.m_kind && m_checkboxCharPos == p_other.m_checkboxCharPos &&
           m_replacement == p_other.m_replacement &&
           m_imageName == p_other.m_imageName && m_imageSize == p_other.m_imageSize &&
           m_backgroundColor == p_other.m_backgroundColor;
  }

  int m_start = 0;
  int m_end = 0;
  int m_hiddenStart = 0;
  int m_hiddenEnd = 0;
  ConcealKind m_kind = ConcealKind::Ellipsis;
  int m_checkboxCharPos = -1;
  QString m_replacement;
  QString m_imageName;
  QSize m_imageSize;
  QColor m_backgroundColor;
};

// Block-local UTF-16 offsets. Ordinary runs are implicit. A marker is atomic,
// even if its painted text has several code units. At a zero-width boundary
// Start chooses the first hidden position and End skips all adjacent hides.
class ConcealPositionMap {
public:
  enum class Edge { Start, End };

  void append(const ConcealedRange &p_range) {
    const int start = p_range.m_hiddenStart;
    const int end = p_range.m_hiddenEnd;
    Q_ASSERT(start < end && (m_spans.isEmpty() || start >= m_spans.last().m_end));
    int width = 1; // Bullet, checkbox, quote indent or image placeholder.
    if (p_range.m_kind == ConcealKind::Syntax) {
      width = 0;
    } else if (p_range.m_kind == ConcealKind::Ellipsis) {
      width = 3;
    } else if (p_range.m_kind == ConcealKind::ReplaceText) {
      width = static_cast<int>(p_range.m_replacement.size());
    }
    const int offset = m_spans.isEmpty() ? 0 : m_spans.last().m_displayEnd - m_spans.last().m_end;
    m_spans.append({start, end, start + offset, start + offset + width});
  }

  bool isEmpty() const { return m_spans.isEmpty(); }

  int toDisplay(int p_source, Edge p_edge) const {
    int offset = 0;
    for (const auto &span : m_spans) {
      if (p_source <= span.m_start) break;
      if (p_source < span.m_end) {
        return p_edge == Edge::Start ? span.m_displayStart : span.m_displayEnd;
      }
      offset = span.m_displayEnd - span.m_end;
    }
    return p_source + offset;
  }

  int toSource(int p_display, Edge p_edge) const {
    int offset = 0;
    for (const auto &span : m_spans) {
      if (p_display < span.m_displayStart ||
          (p_display == span.m_displayStart && p_edge == Edge::Start)) break;
      if (p_display == span.m_displayStart && p_display < span.m_displayEnd) return span.m_start;
      if (p_display < span.m_displayEnd) {
        return p_edge == Edge::Start ? span.m_start : span.m_end;
      }
      offset = span.m_end - span.m_displayEnd;
    }
    return p_display + offset;
  }

private:
  struct Span {
    int m_start;
    int m_end;
    int m_displayStart;
    int m_displayEnd;
  };
  QVector<Span> m_spans;
};

struct LiveFormatSpec {
  bool operator==(const LiveFormatSpec &p_other) const {
    return m_start == p_other.m_start && m_end == p_other.m_end && m_kind == p_other.m_kind;
  }

  int m_start = 0;
  int m_end = 0;
  md::LivePreviewFormatKind m_kind = md::LivePreviewFormatKind::Superscript;
};

struct ConcealPaintData {
  ConcealKind m_kind = ConcealKind::Ellipsis;
  int m_hiddenStart = 0;
  int m_hiddenEnd = 0;
  int m_checkboxCharPos = -1;
  // Block-relative, just like the source QTextLine positions.
  QRectF m_rect;
  QSharedPointer<QTextLayout> m_layout;
  QString m_imageName;
  QColor m_backgroundColor;
};

// Data about a block layout.
struct BlockLayoutData {
  void reset() {
    m_offset = -1;
    m_rect = QRectF();
    m_markers.clear();
    m_images.clear();
    m_widgets.clear();
    m_concealMarkers.clear();
    m_positions = {};
    m_liveCollapsed = false;
    m_livePreviewOnly = false;
  }

  bool isNull() const { return m_rect.isNull(); }

  bool hasOffset() const { return m_offset > -1 && !m_rect.isNull(); }

  qreal top() const {
    Q_ASSERT(hasOffset());
    return m_offset;
  }

  qreal bottom() const {
    Q_ASSERT(hasOffset());
    return m_offset + m_rect.height();
  }

  static QSharedPointer<BlockLayoutData> get(const QTextBlock &p_block) {
    auto blockData = TextBlockData::get(p_block);
    auto data = blockData->getBlockLayoutData();
    if (!data) {
      data.reset(new BlockLayoutData());
      blockData->setBlockLayoutData(data);
    }
    return data;
  }

  // Submissions survive reset(); only a source revision change invalidates them.
  QVector<ConcealedRange> m_concealedRanges;
  int m_concealRevision = -1;
  QVector<ConcealPaintData> m_concealMarkers;
  ConcealPositionMap m_positions;

  // Remember the ordinary cache policy while synthetic glyphs require caching.
  bool m_concealOwnsCache = false;
  bool m_sourceCacheEnabled = false;

  // Live Preview block collapse states.
  bool m_liveCollapsed = false;
  bool m_livePreviewOnly = false;

  // Y offset of this block.
  // -1 for invalid.
  qreal m_offset = -1;

  // The bounding rect of this block, including the margins.
  // Null for invalid.
  QRectF m_rect;

  // Markers to draw for this block.
  // Y is the offset within this block.
  QVector<Marker> m_markers;

  // Images to draw for this block.
  // Y is the offset within this block.
  QVector<ImagePaintData> m_images;

  // Geometry reserved for interactive preview widgets anchored to this block.
  // Y is the offset within this block.
  QVector<WidgetPaintData> m_widgets;
};

} // namespace vte
#endif // TEXTDOCUMENTLAYOUTDATA_H
