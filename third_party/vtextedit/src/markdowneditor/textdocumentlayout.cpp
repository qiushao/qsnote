#include "textdocumentlayout.h"

#include <QDebug>
#include <QFont>
#include <QFontDatabase>
#include <QScopedValueRollback>
#include <QtMath>
#include <QFontMetrics>
#include <QLoggingCategory>
#include <QPainter>
#include <QPainterPath>
#include <QPointF>
#include <QStyle>
#include <QTextBlock>
#include <QTextBoundaryFinder>
#include <QTextDocument>
#include <QTextFrame>
#include <QTextLayout>
#include <QTimer>

#include <algorithm>
#include <cmath>

#include <vtextedit/previewdata.h>
#include <vtextedit/textblockdata.h>

#include "documentresourcemgr.h"
#include "markdownhighlightblockdata.h"

using namespace vte;

namespace {
// Layout self-healing, reported once per pass. Declared here rather than in
// previewlogging.h because this translation unit is compiled on its own by
// tests/test_markdownfolding, which does not build the preview logging unit.
//
// QtWarningMsg for the same reason the preview categories use it: an embedding
// application must not get a trace it never asked for.
Q_LOGGING_CATEGORY(layoutRepairLog, "vte.layout.repair", QtWarningMsg)

// Where the interactive preview bands end up: the reservation inside the block,
// the block offset it is anchored to, and the document rects published from the
// two together. Same translation-unit-local reasoning as above.
//
//   QT_LOGGING_RULES="vte.layout.geometry=true"
Q_LOGGING_CATEGORY(layoutGeometryLog, "vte.layout.geometry", QtWarningMsg)

// Identify layout overlays independently of syntax highlighting.
constexpr int c_concealFormatProperty = QTextFormat::UserProperty + 0x5654;

constexpr qreal c_liveQuoteIndent = 14.0;

bool validateConcealedRange(const QTextBlock &p_block, const QTextDocument *p_document, int p_start,
                            int p_end, ConcealKind p_kind, int p_checkboxCharPos,
                            const QString &p_replacement, ConcealedRange &p_range,
                            int p_bulletDepth = 1) {
  if (!p_block.isValid() || p_block.document() != p_document || p_start < 0 || p_end <= p_start ||
      p_end > p_block.length() - 1) {
    return false;
  }
  const QString text = p_block.text();
  QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
  finder.setPosition(p_end);
  if (!finder.isAtBoundary()) {
    return false;
  }
  finder.setPosition(p_start);
  if (!finder.isAtBoundary()) {
    return false;
  }
  if (p_kind != ConcealKind::Ellipsis) {
    if (p_kind == ConcealKind::ReplaceText && p_replacement.isEmpty()) {
      return false;
    }
    p_range = {};
    p_range.m_start = p_start;
    p_range.m_end = p_end;
    p_range.m_hiddenStart = p_start;
    p_range.m_hiddenEnd = p_end;
    p_range.m_kind = p_kind;
    p_range.m_checkboxCharPos = p_checkboxCharPos;
    p_range.m_bulletDepth = p_bulletDepth;
    p_range.m_replacement = p_replacement;
    return true;
  }
  // Ten clusters suffice to prove that the nine-cluster display is shorter.
  int prefixEnd = p_start;
  for (int i = 0; i < 10; ++i) {
    const int next = finder.toNextBoundary();
    if (next < 0 || next > p_end) {
      return false;
    }
    if (i == 2) {
      prefixEnd = next;
    }
  }
  finder.setPosition(p_end);
  for (int i = 0; i < 3; ++i) {
    finder.toPreviousBoundary();
  }
  p_range = {};
  p_range.m_start = p_start;
  p_range.m_end = p_end;
  p_range.m_hiddenStart = prefixEnd;
  p_range.m_hiddenEnd = static_cast<int>(finder.position());
  p_range.m_kind = ConcealKind::Ellipsis;
  return true;
}

bool concealedAtCursor(const QTextBlock &p_block, const ConcealedRange &p_range, int p_cursor) {
  if (p_range.m_kind != ConcealKind::Ellipsis) {
    return p_cursor < p_block.position() || p_cursor >= p_block.position() + p_block.length();
  }
  const int column = p_cursor < 0 ? -1 : p_cursor - p_block.position();
  return column < p_range.m_start || column >= p_range.m_end;
}

QVector<QTextLayout::FormatRange> sourceFormats(QTextLayout *p_layout) {
  auto formats = p_layout->formats();
  formats.erase(std::remove_if(formats.begin(), formats.end(),
                               [](const QTextLayout::FormatRange &p_range) {
                                 return p_range.format.hasProperty(c_concealFormatProperty);
                               }),
                formats.end());
  return formats;
}

// A font with empty outlines and zero advances preserves the source offsets in
// the document's own layout. One cluster reserves the measured replacement width.
QString blankFontFamily() {
  static const QString family = [] {
    const int id = QFontDatabase::addApplicationFont(
        QStringLiteral(":/vtextedit/editor/data/conceal/blank.ttf"));
    return QFontDatabase::applicationFontFamilies(id).value(0);
  }();
  return family;
}

using Formats = QVector<QTextLayout::FormatRange>;

void addOverlay(Formats &p_formats, int p_start, int p_length, QTextCharFormat p_format) {
  p_format.setProperty(c_concealFormatProperty, p_formats.size() + 1);
  p_formats.append({p_start, p_length, p_format});
}

void prepareConcealment(const QTextBlock &p_block, const QVector<ConcealedRange> &p_ranges,
                        const QTextCharFormat &p_format, QPaintDevice *p_device,
                        qreal p_availableWidth, Formats &p_formats, BlockLayoutData &p_data) {
  if (p_ranges.isEmpty() || blankFontFamily().isEmpty()) return;
  const QString text = p_block.text();
  QTextCharFormat zeroWidth;
  zeroWidth.setFontFamilies({blankFontFamily()});
  zeroWidth.setFontStyleStrategy(QFont::NoFontMerging);
  zeroWidth.setFontLetterSpacingType(QFont::AbsoluteSpacing);
  zeroWidth.setFontLetterSpacing(0);
  zeroWidth.setFontWordSpacing(0);
  QVector<int> hiddenTabs;
  for (const auto &range : p_ranges) {
    const int start = range.m_hiddenStart;
    const int end = range.m_hiddenEnd;
    if (range.m_kind == ConcealKind::Syntax) {
      addOverlay(p_formats, start, end - start, zeroWidth);
      p_data.m_positions.append(range);
      continue;
    }
    if (range.m_kind == ConcealKind::Ellipsis) {
      addOverlay(p_formats, range.m_start, range.m_end - range.m_start, p_format);
    }
    QTextCharFormat format;
    const auto &formats = p_formats;
    for (const auto &item : formats) {
      if (item.start <= start && start < item.start + item.length) format.merge(item.format);
    }
    format.clearProperty(c_concealFormatProperty);
    auto font = format.font().resolve(p_block.document()->defaultFont());
    const QFontMetricsF fm(font, p_device);
    qreal width = 0;
    int height = 0;
    ConcealPaintData marker;
    marker.m_kind = range.m_kind;
    marker.m_hiddenStart = start;
    marker.m_hiddenEnd = end;
    marker.m_checkboxCharPos = range.m_checkboxCharPos;
    marker.m_bulletDepth = range.m_bulletDepth;
    switch (range.m_kind) {
    case ConcealKind::QuotePrefix:
      width = c_liveQuoteIndent;
      break;
    case ConcealKind::TaskUnchecked:
    case ConcealKind::TaskChecked:
      width = qBound(16.0, fm.height() * 0.88, 26.0) + 6.0;
      break;
    case ConcealKind::InlineImage: {
      auto size = range.m_imageSize;
      const int maxWidth = p_availableWidth > 20 ? int(p_availableWidth - 8) : 800;
      if (size.width() > maxWidth || size.height() > 400) {
        size.scale(maxWidth, 400, Qt::KeepAspectRatio);
      }
      width = size.width() + 4;
      height = size.height();
      marker.m_imageName = range.m_imageName;
      marker.m_backgroundColor = range.m_backgroundColor;
      break;
    }
    default: {
      const auto label = range.m_kind == ConcealKind::ReplaceText ? range.m_replacement
                         : range.m_kind == ConcealKind::Bullet ? QString(1, QChar(0x2022))
                                                              : QString(3, QChar(0x00b7));
      // Neutral dots inherit the surrounding script. Resolve fallback with
      // the retained graphemes before measuring a stand-alone marker.
      if (range.m_kind == ConcealKind::Ellipsis) {
        const auto prefix = text.mid(range.m_start, start - range.m_start);
        QTextLayout context(prefix + label + text.mid(end, range.m_end - end), font, p_device);
        context.beginLayout();
        auto line = context.createLine();
        line.setNumColumns(context.text().size());
        context.endLayout();
        const auto runs = line.glyphRuns(prefix.size(), label.size());
        if (!runs.isEmpty()) font.setFamily(runs.first().rawFont().familyName());
      }
      if (range.m_kind == ConcealKind::ReplaceText) {
        bool hasEmoji = false;
        for (const QChar ch : label) {
          if (ch.isSurrogate() || ch.unicode() >= 0x2600) {
            hasEmoji = true;
            break;
          }
        }
        if (hasEmoji) {
          QStringList fams = font.families();
          if (fams.isEmpty() && !font.family().isEmpty()) {
            fams.append(font.family());
          }
          if (!fams.contains(QStringLiteral("Noto Color Emoji"))) {
            fams.append(QStringLiteral("Noto Color Emoji"));
            font.setFamilies(fams);
          }
        }
      }
      auto layout = QSharedPointer<QTextLayout>::create(label, font, p_device);
      QTextOption option;
      option.setWrapMode(QTextOption::NoWrap);
      option.setTextDirection(p_block.textDirection());
      layout->setTextOption(option);
      format.setFont(font);
      format.setVerticalAlignment(QTextCharFormat::AlignNormal);
      layout->setFormats({{0, int(label.size()), format}});
      layout->setCacheEnabled(true);
      layout->beginLayout();
      auto line = layout->createLine();
      if (line.isValid()) line.setNumColumns(label.size());
      layout->endLayout();
      if (!line.isValid() || line.horizontalAdvance() <= 0) continue;
      width = line.horizontalAdvance();
      marker.m_layout = layout;
      break;
    }
    }

    auto blank = zeroWidth;
    if (height > fm.height()) blank.setProperty(QTextFormat::FontPixelSize, qCeil(height / 0.9));
    addOverlay(p_formats, start, end - start, blank);
    if (width > 0) {
      int carrier = start;
      while (carrier + 1 < end &&
             (text.at(carrier).isSpace() || text.at(carrier) == QChar::SoftHyphen)) ++carrier;
      const int previous = hiddenTabs.size();
      for (int i = start; i < end; ++i) {
        if (text.at(i) == QLatin1Char('\t')) hiddenTabs.append(i);
      }
      blank.setFontLetterSpacing(width - (hiddenTabs.size() - previous));
      addOverlay(p_formats, carrier, 1, blank);
      if (range.m_kind != ConcealKind::QuotePrefix) {
        marker.m_rect.setWidth(width);
        p_data.m_concealMarkers.append(marker);
      }
    }
    p_data.m_positions.append(range);
  }

  if (hiddenTabs.isEmpty()) return;
  // Tabs ignore font advances. Measure ordinary stops without the hidden tabs,
  // then give each hidden tab one pixel already deducted from its marker.
  auto option = p_block.layout()->textOption();
  auto probeText = text;
  for (int tab : hiddenTabs) probeText[tab] = QLatin1Char(' ');
  QTextLayout probe(probeText, p_block.document()->defaultFont(), p_device);
  probe.setTextOption(option);
  probe.setFormats(p_formats);
  probe.beginLayout();
  while (true) {
    auto line = probe.createLine();
    if (!line.isValid()) break;
    line.setLineWidth(p_availableWidth);
  }
  probe.endLayout();
  QList<qreal> stops;
  for (int i = text.indexOf(QLatin1Char('\t')); i >= 0; i = text.indexOf(QLatin1Char('\t'), i + 1)) {
    const auto line = probe.lineForTextPosition(i);
    if (!line.isValid()) continue;
    qreal stop = line.cursorToX(i + 1);
    if (probeText.at(i) != QLatin1Char('\t')) {
      stop += 1;
      while (stops.contains(stop)) ++stop;
    }
    stops.append(stop);
  }
  std::sort(stops.begin(), stops.end());
  option.setTabArray(stops);
  p_block.layout()->setTextOption(option);
}

void positionMarkers(QTextLayout *p_layout, BlockLayoutData &p_data) {
  for (auto &marker : p_data.m_concealMarkers) {
    const auto line = p_layout->lineForTextPosition(marker.m_hiddenStart);
    if (!line.isValid()) continue;
    const qreal x = qMin(line.cursorToX(marker.m_hiddenStart), line.cursorToX(marker.m_hiddenEnd));
    marker.m_rect = QRectF(x, line.y(), marker.m_rect.width(), line.height());
    if (marker.m_layout) {
      auto label = marker.m_layout->lineAt(0);
      label.setPosition(QPointF(0, line.ascent() - label.ascent()));
    }
  }
}
} // namespace

const int TextDocumentLayout::c_markerThickness = 2;

const int TextDocumentLayout::c_maxInlineImageHeight = 400;

const int TextDocumentLayout::c_imagePadding = 2;

const int TextDocumentLayout::c_cursorGeometryWidth = 4;

const int TextDocumentLayout::c_widgetPreviewPadding = 2;

static bool realEqual(qreal p_a, qreal p_b) { return qAbs(p_a - p_b) < 1e-8; }

TextDocumentLayout::PassGuard::~PassGuard() {
  Q_ASSERT(m_layout->m_passDepth > 0);
  if (--m_layout->m_passDepth > 0) {
    // An outer pass is still running, so the document is still off limits.
    return;
  }

  if (m_layout->m_idleNotificationOwed) {
    m_layout->m_idleNotificationOwed = false;
    // Only arms timers on the other side; see becameIdle()'s contract.
    emit m_layout->becameIdle();
  }
  if (m_layout->m_concealGeometryChanged && m_layout->m_pendingConcealBlocks.isEmpty()) {
    m_layout->m_concealGeometryChanged = false;
    emit m_layout->concealmentChanged();
  }
}

TextDocumentLayout::TextDocumentLayout(QTextDocument *p_doc, DocumentResourceMgr *p_resourceMgr)
    : QAbstractTextDocumentLayout(p_doc), m_margin(p_doc->documentMargin()),
      m_resourceMgr(p_resourceMgr) {
  // IME cancellation and rehighlighting replace the block formats. Reapply
  // overlays synchronously after Qt finishes its documentChanged() callback.
  connect(p_doc, &QTextDocument::contentsChanged, this, &TextDocumentLayout::flushConcealRelayout);
  connect(p_doc, &QTextDocument::contentsChange, this, [this](int p_from, int, int p_added) {
    for (auto block = document()->findBlock(p_from);
         block.isValid() && block.position() <= p_from + p_added; block = block.next()) {
      const auto data = BlockLayoutData::get(block);
      if (data->m_concealRevision != block.revision() && !data->m_positions.isEmpty()) {
        applyLayoutFormats(block, sourceFormats(block.layout()));
      }
    }
  });
  connect(this, &TextDocumentLayout::becameIdle, this, [this]() {
    if (m_pendingConcealBlocks.isEmpty() || m_concealTimerPending) {
      return;
    }
    m_concealTimerPending = true;
    QTimer::singleShot(0, this, [this]() {
      m_concealTimerPending = false;
      flushConcealRelayout();
    });
  });
}

bool TextDocumentLayout::conceal(const QTextBlock &p_block, int p_start, int p_end) {
  ConcealedRange range;
  if (!validateConcealedRange(p_block, document(), p_start, p_end, ConcealKind::Ellipsis, -1,
                              QString(), range)) {
    return false;
  }
  auto data = BlockLayoutData::get(p_block);
  // Do not retain any previous coordinates after an edit to their block.
  const bool current = data->m_concealRevision == p_block.revision();
  if (current) {
    const auto next = std::lower_bound(
        data->m_concealedRanges.cbegin(), data->m_concealedRanges.cend(), p_start,
        [](const ConcealedRange &p_range, int p_position) { return p_range.m_start < p_position; });
    if (next != data->m_concealedRanges.cend() && *next == range) {
      return true;
    }
    if ((next != data->m_concealedRanges.cend() && next->m_start < p_end) ||
        (next != data->m_concealedRanges.cbegin() && (next - 1)->m_end > p_start)) {
      return false;
    }
    const int index = static_cast<int>(next - data->m_concealedRanges.cbegin());
    data->m_concealedRanges.insert(index, range);
  } else {
    data->m_concealedRanges = {range};
  }
  data->m_concealRevision = p_block.revision();
  if (!m_concealBlocks.contains(p_block)) {
    m_concealBlocks.append(p_block);
  }
  queueConcealRelayout(p_block);
  flushConcealRelayout();
  return true;
}

bool TextDocumentLayout::setConcealedRanges(const QVector<ConcealSpec> &p_ranges) {
  auto specs = p_ranges;
  // Validate every block before using its position in the ordering.
  for (const auto &spec : specs) {
    if (!spec.m_block.isValid() || spec.m_block.document() != document()) {
      return false;
    }
  }
  std::sort(specs.begin(), specs.end(), [](const ConcealSpec &p_a, const ConcealSpec &p_b) {
    if (p_a.m_block.position() != p_b.m_block.position()) {
      return p_a.m_block.position() < p_b.m_block.position();
    }
    return p_a.m_start != p_b.m_start ? p_a.m_start < p_b.m_start : p_a.m_end < p_b.m_end;
  });
  struct Submission {
    QTextBlock m_block;
    QVector<ConcealedRange> m_ranges;
  };
  QVector<Submission> submissions;
  for (const auto &spec : specs) {
    if (!submissions.isEmpty() && submissions.constLast().m_block == spec.m_block &&
        !submissions.constLast().m_ranges.isEmpty()) {
      auto &last = submissions.last().m_ranges.last();
      if (last.m_start == spec.m_start && last.m_end == spec.m_end &&
          last.m_kind == spec.m_kind) {
        continue;
      }
      if (spec.m_start < last.m_end) {
        // For live preview syntax spans (e.g. nested formatting or link inside bold),
        // ignore overlapping duplicates rather than rejecting the whole batch.
        if (spec.m_kind != ConcealKind::Ellipsis) {
          continue;
        }
        return false;
      }
      // Coalesce adjacent zero-width Syntax hides (e.g. `***bold italic***`).
      if (spec.m_kind == ConcealKind::Syntax && last.m_kind == ConcealKind::Syntax &&
          spec.m_start == last.m_end) {
        ConcealedRange merged;
        if (validateConcealedRange(spec.m_block, document(), last.m_start, spec.m_end,
                                   ConcealKind::Syntax, -1, QString(), merged)) {
          last = merged;
          continue;
        }
      }
    }
    ConcealedRange range;
    if (!validateConcealedRange(spec.m_block, document(), spec.m_start, spec.m_end, spec.m_kind,
                                spec.m_checkboxCharPos, spec.m_replacement, range,
                                spec.m_bulletDepth)) {
      if (spec.m_kind != ConcealKind::Ellipsis) {
        continue;
      }
      return false;
    }
    if (submissions.isEmpty() || submissions.constLast().m_block != spec.m_block) {
      submissions.append({spec.m_block, {}});
    }
    submissions.last().m_ranges.append(range);
  }

  // Validation is complete. Merge the old/new participating blocks, not the
  // whole document. Live handles retain their order when preceding blocks move.
  m_concealBlocks.erase(
      std::remove_if(m_concealBlocks.begin(), m_concealBlocks.end(),
                     [](const QTextBlock &p_block) { return !p_block.isValid(); }),
      m_concealBlocks.end());
  std::sort(
      m_concealBlocks.begin(), m_concealBlocks.end(),
      [](const QTextBlock &p_a, const QTextBlock &p_b) { return p_a.position() < p_b.position(); });
  int oldIndex = 0;
  QVector<QTextBlock> blocks;
  blocks.reserve(submissions.size());
  for (auto &submission : submissions) {
    while (oldIndex < m_concealBlocks.size() &&
           m_concealBlocks.at(oldIndex).position() < submission.m_block.position()) {
      const auto block = m_concealBlocks.at(oldIndex++);
      auto data = BlockLayoutData::get(block);
      data->m_concealedRanges.clear();
      data->m_concealRevision = -1;
      queueConcealRelayout(block);
    }
    if (oldIndex < m_concealBlocks.size() && m_concealBlocks.at(oldIndex) == submission.m_block) {
      ++oldIndex;
    }
    auto data = BlockLayoutData::get(submission.m_block);
    if (data->m_concealRevision != submission.m_block.revision() ||
        data->m_concealedRanges != submission.m_ranges) {
      data->m_concealedRanges = std::move(submission.m_ranges);
      data->m_concealRevision = submission.m_block.revision();
      queueConcealRelayout(submission.m_block);
    }
    blocks.append(submission.m_block);
  }
  while (oldIndex < m_concealBlocks.size()) {
    const auto block = m_concealBlocks.at(oldIndex++);
    auto data = BlockLayoutData::get(block);
    data->m_concealedRanges.clear();
    data->m_concealRevision = -1;
    queueConcealRelayout(block);
  }
  m_concealBlocks = std::move(blocks);
  flushConcealRelayout();
  return true;
}

void TextDocumentLayout::setConcealFormat(const QTextCharFormat &p_format) {
  if (m_concealFormat == p_format) {
    return;
  }
  m_concealFormat = p_format;
  for (const auto &block : m_concealBlocks) {
    if (!block.isValid() || !block.isVisible() || !block.layout()->preeditAreaText().isEmpty()) {
      continue;
    }
    const auto data = BlockLayoutData::get(block);
    if (data->m_concealRevision != block.revision()) {
      continue;
    }
    for (const auto &range : data->m_concealedRanges) {
      if (concealedAtCursor(block, range, m_concealCursor)) {
        queueConcealRelayout(block);
        break;
      }
    }
  }
  flushConcealRelayout();
}

void TextDocumentLayout::setConcealCursorPosition(int p_position) {
  if (m_concealCursor == p_position) {
    return;
  }
  const int oldPosition = m_concealCursor;
  m_concealCursor = p_position;
  const auto oldBlock = oldPosition < 0 ? QTextBlock() : document()->findBlock(oldPosition);
  const auto newBlock = p_position < 0 ? QTextBlock() : document()->findBlock(p_position);
  for (const auto &block : {oldBlock, newBlock}) {
    if (!block.isValid() || !block.isVisible() || !block.layout()->preeditAreaText().isEmpty()) {
      if (oldBlock == newBlock) {
        break;
      }
      continue;
    }
    const auto data = BlockLayoutData::get(block);
    bool queued = false;
    if (data->m_concealRevision == block.revision()) {
      for (const auto &range : data->m_concealedRanges) {
        if (concealedAtCursor(block, range, oldPosition) !=
            concealedAtCursor(block, range, p_position)) {
          queueConcealRelayout(block);
          queued = true;
          break;
        }
      }
    }
    if (m_livePreviewEnabled && oldBlock != newBlock) {
      md::LivePreviewBlockRange liveRange;
      if (isBlockInLivePreviewRange(block.blockNumber(), liveRange) &&
          isLiveRangeCollapsedAtCursor(liveRange, oldPosition) !=
              isLiveRangeCollapsedAtCursor(liveRange, p_position)) {
        for (int bn = liveRange.m_startBlock; bn <= liveRange.m_endBlock; ++bn) {
          const auto b = document()->findBlockByNumber(bn);
          if (b.isValid()) {
            queueConcealRelayout(b);
          }
        }
        queued = true;
      }
      if (!queued && (m_liveBlockDecors.contains(block.blockNumber()) ||
                      m_liveBlockFormats.contains(block.blockNumber()))) {
        queueConcealRelayout(block);
        queued = true;
      }
      if (!queued && m_previewEnabled) {
        const auto previews = unclaimedPreviewData(block);
        for (const auto *pd : previews) {
          if (pd && pd->getImageData() && pd->getImageData()->m_inline) {
            queueConcealRelayout(block);
            break;
          }
        }
      }
    }
    if (oldBlock == newBlock) {
      break;
    }
  }
  flushConcealRelayout();
}

void TextDocumentLayout::setLivePreviewEnabled(bool p_enabled) {
  if (m_livePreviewEnabled == p_enabled) {
    return;
  }
  m_livePreviewEnabled = p_enabled;
  if (!m_livePreviewEnabled) {
    m_liveFocusedPreviewBlock = -1;
    m_liveBlockDecors.clear();
    m_liveBlockFormats.clear();
    m_liveBlockRanges.clear();
    m_liveBlockToRange.clear();
  }
  relayout();
}

void TextDocumentLayout::setLivePreviewFocusedBlock(int p_blockNumber) {
  if (m_liveFocusedPreviewBlock == p_blockNumber) {
    return;
  }
  const int oldBlock = m_liveFocusedPreviewBlock;
  m_liveFocusedPreviewBlock = p_blockNumber;
  if (!m_livePreviewEnabled) {
    return;
  }
  const auto relayoutRangeOf = [this](int p_bn) {
    if (p_bn < 0) {
      return;
    }
    md::LivePreviewBlockRange range;
    if (!isBlockInLivePreviewRange(p_bn, range)) {
      return;
    }
    for (int bn = range.m_startBlock; bn <= range.m_endBlock; ++bn) {
      const QTextBlock blk = document()->findBlockByNumber(bn);
      if (blk.isValid()) {
        queueConcealRelayout(blk);
      }
    }
  };
  relayoutRangeOf(oldBlock);
  relayoutRangeOf(p_blockNumber);
  flushConcealRelayout();
}

void TextDocumentLayout::setLivePreviewDecorations(
    const QVector<md::LivePreviewBlockDecor> &p_decors,
    const QVector<md::LivePreviewBlockRange> &p_ranges,
    const QVector<BlockFormatSpec> &p_formats) {
  QHash<int, md::LivePreviewBlockDecor> newDecors;
  newDecors.reserve(p_decors.size());
  for (const auto &d : p_decors) {
    newDecors.insert(d.m_blockNumber, d);
  }
  QHash<int, QVector<LiveFormatSpec>> newFormats;
  for (const auto &f : p_formats) {
    if (!f.m_block.isValid() || f.m_block.document() != document() || f.m_start < 0 ||
        f.m_end <= f.m_start || f.m_end > f.m_block.length() - 1) {
      continue;
    }
    newFormats[f.m_block.blockNumber()].append({f.m_start, f.m_end, f.m_kind});
  }
  if (newDecors == m_liveBlockDecors && newFormats == m_liveBlockFormats &&
      p_ranges == m_liveBlockRanges) {
    return;
  }

  OrderedIntSet dirty;
  for (auto it = m_liveBlockDecors.cbegin(); it != m_liveBlockDecors.cend(); ++it) {
    const auto found = newDecors.constFind(it.key());
    if (found == newDecors.cend() || !(found.value() == it.value())) {
      dirty.insert(it.key(), QMapDummyValue());
    }
  }
  for (auto it = newDecors.cbegin(); it != newDecors.cend(); ++it) {
    const auto found = m_liveBlockDecors.constFind(it.key());
    if (found == m_liveBlockDecors.cend() || !(found.value() == it.value())) {
      dirty.insert(it.key(), QMapDummyValue());
    }
  }
  for (auto it = m_liveBlockFormats.cbegin(); it != m_liveBlockFormats.cend(); ++it) {
    const auto found = newFormats.constFind(it.key());
    if (found == newFormats.cend() || !(found.value() == it.value())) {
      dirty.insert(it.key(), QMapDummyValue());
    }
  }
  for (auto it = newFormats.cbegin(); it != newFormats.cend(); ++it) {
    const auto found = m_liveBlockFormats.constFind(it.key());
    if (found == m_liveBlockFormats.cend() || !(found.value() == it.value())) {
      dirty.insert(it.key(), QMapDummyValue());
    }
  }
  if (p_ranges != m_liveBlockRanges) {
    for (const auto &r : m_liveBlockRanges) {
      for (int bn = r.m_startBlock; bn <= r.m_endBlock; ++bn) {
        dirty.insert(bn, QMapDummyValue());
      }
    }
    for (const auto &r : p_ranges) {
      for (int bn = r.m_startBlock; bn <= r.m_endBlock; ++bn) {
        dirty.insert(bn, QMapDummyValue());
      }
    }
  }

  m_liveBlockDecors = std::move(newDecors);
  m_liveBlockFormats = std::move(newFormats);
  m_liveBlockRanges = p_ranges;
  m_liveBlockToRange.clear();
  for (int i = 0; i < m_liveBlockRanges.size(); ++i) {
    const auto &r = m_liveBlockRanges.at(i);
    for (int bn = r.m_startBlock; bn <= r.m_endBlock; ++bn) {
      m_liveBlockToRange.insert(bn, i);
    }
  }

  if (m_livePreviewEnabled && !dirty.isEmpty()) {
    for (auto it = dirty.keyBegin(); it != dirty.keyEnd(); ++it) {
      const auto blk = document()->findBlockByNumber(*it);
      if (blk.isValid()) {
        queueConcealRelayout(blk);
      }
    }
    flushConcealRelayout();
  }
}

void TextDocumentLayout::setLivePreviewColors(const QColor &p_accent, const QColor &p_muted,
                                              const QColor &p_codeBg, const QColor &p_border) {
  if (m_liveAccentColor == p_accent && m_liveMutedColor == p_muted &&
      m_liveCodeBgColor == p_codeBg && m_liveBorderColor == p_border) {
    return;
  }
  m_liveAccentColor = p_accent;
  m_liveMutedColor = p_muted;
  m_liveCodeBgColor = p_codeBg;
  m_liveBorderColor = p_border;
  if (m_livePreviewEnabled) {
    emit update(QRectF(0., 0., 1000000000., 1000000000.));
  }
}

bool TextDocumentLayout::taskCheckboxAt(const QPointF &p_point, int &p_charPos,
                                        bool &p_checked) const {
  if (!m_livePreviewEnabled) {
    return false;
  }
  const int bn = findBlockByPosition(p_point);
  if (bn < 0) {
    return false;
  }
  const QTextBlock block = document()->findBlockByNumber(bn);
  if (!block.isValid() || !block.isVisible()) {
    return false;
  }
  const auto data = BlockLayoutData::get(block);
  if (!data || !data->hasOffset() || data->m_liveCollapsed || data->m_livePreviewOnly) {
    return false;
  }
  const QPointF local = p_point - QPointF(0, data->top());
  for (const auto &marker : data->m_concealMarkers) {
    if ((marker.m_kind == ConcealKind::TaskUnchecked ||
         marker.m_kind == ConcealKind::TaskChecked) &&
        marker.m_checkboxCharPos >= 0 &&
        marker.m_rect.adjusted(-2, -2, 2, 2).contains(local)) {
      p_charPos = marker.m_checkboxCharPos;
      p_checked = marker.m_kind == ConcealKind::TaskChecked;
      return true;
    }
  }
  return false;
}

bool TextDocumentLayout::isLiveRangePreviewReady(const md::LivePreviewBlockRange &p_range) const {
  if (!m_previewEnabled || p_range.m_previewBlock < 0) {
    return false;
  }
  const QTextBlock previewBlock = document()->findBlockByNumber(p_range.m_previewBlock);
  if (!previewBlock.isValid() || !previewBlock.isVisible()) {
    return false;
  }
  if (!const_cast<TextDocumentLayout *>(this)
           ->widgetSpecsForBlock(previewBlock, PreviewPlacement::BlockAfterSource)
           .isEmpty()) {
    return true;
  }
  const auto previews = unclaimedPreviewData(previewBlock);
  if (previews.size() == 1) {
    const auto *img = previews.first() ? previews.first()->getImageData() : nullptr;
    if (img && !img->m_inline && m_resourceMgr->findImage(img->m_imageName) != nullptr) {
      return true;
    }
  }
  return false;
}

bool TextDocumentLayout::isLiveRangeAlwaysCollapsed(const md::LivePreviewBlockRange &p_range) const {
  if (!m_previewEnabled || p_range.m_previewBlock < 0) {
    return false;
  }
  const QTextBlock previewBlock = document()->findBlockByNumber(p_range.m_previewBlock);
  if (!previewBlock.isValid() || !previewBlock.isVisible()) {
    return false;
  }
  const auto specs = const_cast<TextDocumentLayout *>(this)
                         ->widgetSpecsForBlock(previewBlock, PreviewPlacement::BlockAfterSource);
  for (const auto *spec : specs) {
    if (spec && spec->m_alwaysCollapseInLivePreview) {
      return true;
    }
  }
  return false;
}

bool TextDocumentLayout::isLiveRangeCollapsedAtCursor(const md::LivePreviewBlockRange &p_range,
                                                      int p_cursor) const {
  if (!m_livePreviewEnabled) {
    return false;
  }
  if (isLiveRangeAlwaysCollapsed(p_range)) {
    return true;
  }
  if (m_liveFocusedPreviewBlock >= p_range.m_startBlock &&
      m_liveFocusedPreviewBlock <= p_range.m_endBlock) {
    return isLiveRangePreviewReady(p_range);
  }
  if (p_cursor >= 0) {
    const QTextBlock cursorBlock = document()->findBlock(p_cursor);
    if (cursorBlock.isValid() && cursorBlock.blockNumber() >= p_range.m_startBlock &&
        cursorBlock.blockNumber() <= p_range.m_endBlock) {
      return false;
    }
  }
  for (int bn = p_range.m_startBlock; bn <= p_range.m_endBlock; ++bn) {
    const QTextBlock blk = document()->findBlockByNumber(bn);
    if (blk.isValid() && blk.layout() && !blk.layout()->preeditAreaText().isEmpty()) {
      return false;
    }
  }
  return isLiveRangePreviewReady(p_range);
}

bool TextDocumentLayout::isBlockInLivePreviewRange(int p_blockNumber,
                                                   md::LivePreviewBlockRange &p_range) const {
  const auto it = m_liveBlockToRange.constFind(p_blockNumber);
  if (it == m_liveBlockToRange.cend()) {
    return false;
  }
  p_range = m_liveBlockRanges.at(it.value());
  return true;
}

void TextDocumentLayout::drawLivePreviewBlockDecor(QPainter *p_painter, const QTextBlock &p_block,
                                                   const BlockLayoutData &p_info,
                                                   const QPointF &p_offset,
                                                   const QRectF &p_clip) const {
  Q_UNUSED(p_clip);
  if (!m_livePreviewEnabled || p_info.m_liveCollapsed || p_info.m_livePreviewOnly) {
    return;
  }
  const int bn = p_block.blockNumber();
  const auto it = m_liveBlockDecors.constFind(bn);
  const auto fmtIt = m_liveBlockFormats.constFind(bn);
  if (it == m_liveBlockDecors.cend() && fmtIt == m_liveBlockFormats.cend()) {
    return;
  }
  const qreal pageW = document()->pageSize().width();
  const qreal contentRight =
      pageW > 0 ? pageW - m_margin : qMax(p_info.m_rect.width() - m_margin, m_margin + 200.0);
  const bool cursorOnBlock =
      m_concealCursor >= p_block.position() &&
      m_concealCursor < p_block.position() + p_block.length();
  const bool dark = m_liveCodeBgColor.isValid() && m_liveCodeBgColor.lightness() < 128;

  if (it != m_liveBlockDecors.cend()) {
    const auto &decor = it.value();

    if (decor.m_codeBlock && m_liveCodeBgColor.isValid()) {
      p_painter->save();
      p_painter->setPen(Qt::NoPen);
      p_painter->setBrush(m_liveCodeBgColor);
      const QRectF bgRect(m_margin - 4.0, p_offset.y(), qMax<qreal>(0.0, contentRight - m_margin + 8.0),
                          p_info.m_rect.height());
      p_painter->drawRect(bgRect);
      p_painter->restore();
    }

    if (decor.m_quoteDepth > 0 && !cursorOnBlock) {
      auto quoteDepthAt = [&](int otherBn) -> int {
        const auto oIt = m_liveBlockDecors.constFind(otherBn);
        if (oIt == m_liveBlockDecors.cend() || oIt->m_quoteDepth <= 0) {
          return 0;
        }
        const auto oBlk = document()->findBlockByNumber(otherBn);
        if (!oBlk.isValid() || !oBlk.isVisible()) {
          return 0;
        }
        if (m_concealCursor >= oBlk.position() &&
            m_concealCursor < oBlk.position() + oBlk.length()) {
          return 0;
        }
        const auto oData = BlockLayoutData::get(oBlk);
        if (oData->m_liveCollapsed || oData->m_livePreviewOnly) {
          return 0;
        }
        return oIt->m_quoteDepth;
      };
      const int prevDepth = quoteDepthAt(bn - 1);
      const int nextDepth = quoteDepthAt(bn + 1);
      p_painter->save();
      p_painter->setRenderHint(QPainter::Antialiasing, true);
      for (int level = 1; level <= decor.m_quoteDepth; ++level) {
        const bool prevSame = prevDepth >= level;
        const bool nextSame = nextDepth >= level;
        const qreal radius = level == 1 ? 6.0 : 5.0;
        const qreal barW = level == 1 ? 4.0 : 3.0;
        const qreal left = m_margin + (level - 1) * c_liveQuoteIndent;
        const qreal right = qMax(left + 16.0, contentRight - (level > 1 ? 6.0 : 0.0));
        const qreal sliceTop = p_offset.y();
        const qreal sliceBottom = p_offset.y() + p_info.m_rect.height();
        const QRectF clipSlice(left, sliceTop, right - left, sliceBottom - sliceTop);
        const QRectF cardRect(left, sliceTop - (prevSame ? radius : 0.0), right - left,
                              (sliceBottom - sliceTop) + (prevSame ? radius : 0.0) +
                                  (nextSame ? radius : 0.0));
        const QColor bgColor = level == 1 ? QColor(dark ? "#1d242e" : "#f8fafc")
                                          : QColor(dark ? "#242d39" : "#f1f5f9");
        const QColor barColor = level == 1 ? QColor(dark ? "#526073" : "#94a3b8")
                                           : QColor(dark ? "#64748b" : "#94a3b8");
        p_painter->save();
        p_painter->setClipRect(clipSlice, Qt::IntersectClip);
        QPainterPath path;
        path.addRoundedRect(cardRect, radius, radius);
        p_painter->fillPath(path, bgColor);
        p_painter->setClipPath(path, Qt::IntersectClip);
        p_painter->fillRect(QRectF(cardRect.left(), cardRect.top(), barW, cardRect.height()),
                            barColor);
        p_painter->restore();
      }
      p_painter->restore();
    }

    if (decor.m_hrule && !cursorOnBlock && m_liveBorderColor.isValid()) {
      p_painter->save();
      const qreal left = m_margin + decor.m_quoteDepth * c_liveQuoteIndent;
      const qreal y = p_offset.y() + p_info.m_rect.height() / 2.0;
      p_painter->fillRect(QRectF(left, y, qMax<qreal>(0.0, contentRight - left), 1.0),
                          m_liveBorderColor);
      p_painter->restore();
    }

    if (decor.m_headingUnderline && m_liveBorderColor.isValid()) {
      p_painter->save();
      const qreal left = m_margin + decor.m_quoteDepth * c_liveQuoteIndent;
      const qreal y = p_offset.y() + p_info.m_rect.height() - 1.5;
      p_painter->fillRect(QRectF(left, y, qMax<qreal>(0.0, contentRight - left), 1.0),
                          m_liveBorderColor);
      p_painter->restore();
    }
  }

  // Draw rounded inline pills (inline code, mark, kbd) matching ReadingView::paintDecorations.
  if (!cursorOnBlock && fmtIt != m_liveBlockFormats.cend() && p_block.layout()) {
    QTextLayout *tl = p_block.layout();
    if (tl->lineCount() > 0 && tl->preeditAreaText().isEmpty()) {
      const QColor codeBg(dark ? "#2b313a" : "#f1f5f9");
      const QColor codeBorder(dark ? "#3f4854" : "#e2e8f0");
      const QColor markBg(dark ? QColor(180, 130, 10, 120) : QColor(254, 240, 138, 200));
      const QColor kbdBg(dark ? "#2d333b" : "#f6f8fa");
      const QColor kbdBorder(dark ? "#545d68" : "#d0d7de");
      const QString text = p_block.text();
      p_painter->save();
      p_painter->setRenderHint(QPainter::Antialiasing, true);
      for (const auto &spec : fmtIt.value()) {
        if (spec.m_kind != md::LivePreviewFormatKind::InlineCode &&
            spec.m_kind != md::LivePreviewFormatKind::Mark &&
            spec.m_kind != md::LivePreviewFormatKind::Kbd) {
          continue;
        }
        const int start = qBound(0, spec.m_start, text.size());
        const int end = qBound(start, spec.m_end, text.size());
        if (end <= start) {
          continue;
        }
        const auto firstLine = tl->lineForTextPosition(start);
        const auto lastLine = tl->lineForTextPosition(end - 1);
        if (!firstLine.isValid() || !lastLine.isValid()) {
          continue;
        }
        for (int li = firstLine.lineNumber(); li <= lastLine.lineNumber(); ++li) {
          const auto line = tl->lineAt(li);
          const int from = qMax(start, line.textStart());
          int to = qMin(end, line.textStart() + line.textLength());
          while (to > from && text.at(to - 1).isSpace()) {
            --to;
          }
          if (to <= from) {
            continue;
          }
          const qreal x1 = line.cursorToX(from);
          const qreal x2 = line.cursorToX(to);
          if (x2 <= x1) {
            continue;
          }
          qreal glyphAscent = line.ascent();
          qreal glyphDescent = line.descent();
          const auto runs = line.glyphRuns(from, to - from);
          if (!runs.isEmpty()) {
            const auto face = runs.first().rawFont();
            glyphAscent = face.ascent();
            glyphDescent = face.descent();
          }
          const qreal baseline = p_offset.y() + line.y() + line.ascent();
          if (spec.m_kind == md::LivePreviewFormatKind::Mark) {
            const qreal left = p_offset.x() + x1 - (from == start ? 2.0 : 0.0);
            const qreal right = p_offset.x() + x2 + (to == end ? 2.0 : 0.0);
            const QRectF rect(QPointF(left, baseline - glyphAscent - 1.0),
                              QPointF(right, baseline + glyphDescent + 1.0));
            QPainterPath path;
            path.addRoundedRect(rect, 3.5, 3.5);
            p_painter->fillPath(path, markBg);
          } else if (spec.m_kind == md::LivePreviewFormatKind::Kbd) {
            const qreal left = p_offset.x() + x1 - (from == start ? 3.5 : 0.0);
            const qreal right = p_offset.x() + x2 + (to == end ? 3.5 : 0.0);
            const QRectF rect(QPointF(left, baseline - glyphAscent - 2.0),
                              QPointF(right, baseline + glyphDescent + 2.0));
            p_painter->setBrush(kbdBg);
            p_painter->setPen(QPen(kbdBorder, 1.0));
            p_painter->drawRoundedRect(rect.adjusted(0.5, 0.5, -0.5, -0.5), 4.0, 4.0);
            p_painter->setPen(QPen(kbdBorder.darker(dark ? 130 : 115), 1.0));
            p_painter->drawLine(QPointF(rect.left() + 3.0, rect.bottom() - 0.5),
                                QPointF(rect.right() - 3.0, rect.bottom() - 0.5));
          } else {
            const qreal left = p_offset.x() + x1 - (from == start ? 2.5 : 0.0);
            const qreal right = p_offset.x() + x2 + (to == end ? 2.5 : 0.0);
            const QRectF rect(QPointF(left, baseline - glyphAscent - 1.5),
                              QPointF(right, baseline + glyphDescent + 1.5));
            QPainterPath path;
            path.addRoundedRect(
                rect.adjusted(from == start ? 0.5 : -4.0, 0.5, to == end ? -0.5 : 4.0, -0.5), 4.0,
                4.0);
            p_painter->save();
            p_painter->setClipRect(rect, Qt::IntersectClip);
            p_painter->setBrush(codeBg);
            p_painter->setPen(QPen(codeBorder, 0.9));
            p_painter->drawPath(path);
            p_painter->restore();
          }
        }
      }
      p_painter->restore();
    }
  }
}

void TextDocumentLayout::drawConcealMarker(QPainter *p_painter, const ConcealPaintData &p_marker,
                                           const QPointF &p_offset,
                                           const QVector<QTextLayout::FormatRange> &p_selections,
                                           const QRectF &p_clip) const {
  if (p_marker.m_kind == ConcealKind::Bullet) {
    const QRectF cell = p_marker.m_rect.translated(p_offset);
    const bool dark = m_liveCodeBgColor.isValid() && m_liveCodeBgColor.lightness() < 128;
    const QColor markerColor(dark ? "#8b98a9" : "#64748b");
    const QFont defFont = document()->defaultFont();
    const qreal fontPx = defFont.pixelSize() > 0
        ? static_cast<qreal>(defFont.pixelSize())
        : (defFont.pointSizeF() > 0 ? defFont.pointSizeF() * 96.0 / 72.0 : 16.0);
    const qreal radius = qMax(2.0, fontPx * 2.8 / 16.0);
    const QPointF center(cell.center().x(), cell.center().y() + 0.5);
    p_painter->save();
    p_painter->setRenderHint(QPainter::Antialiasing, true);
    if (p_marker.m_bulletDepth <= 1) {
      p_painter->setBrush(markerColor);
      p_painter->setPen(Qt::NoPen);
      p_painter->drawEllipse(center, radius, radius);
    } else if (p_marker.m_bulletDepth == 2) {
      p_painter->setBrush(Qt::NoBrush);
      p_painter->setPen(QPen(markerColor, 1.2));
      p_painter->drawEllipse(center, radius, radius);
    } else {
      p_painter->setBrush(markerColor);
      p_painter->setPen(Qt::NoPen);
      p_painter->drawRoundedRect(
          QRectF(center.x() - radius * 0.85, center.y() - radius * 0.85, radius * 1.7,
                 radius * 1.7),
          1.2, 1.2);
    }
    p_painter->restore();
    return;
  }

  if (p_marker.m_kind == ConcealKind::TaskUnchecked ||
      p_marker.m_kind == ConcealKind::TaskChecked) {
    const QRectF cell = p_marker.m_rect.translated(p_offset);
    const qreal side = qBound(15.0, qMin(cell.width() - 6.0, cell.height() - 2.0), 24.0);
    const QRectF box(cell.left() + 1.0, cell.center().y() - side / 2.0, side, side);
    const qreal radius = qMax(3.5, side * 0.22);
    p_painter->save();
    p_painter->setRenderHint(QPainter::Antialiasing, true);
    if (p_marker.m_kind == ConcealKind::TaskChecked) {
      p_painter->setPen(Qt::NoPen);
      p_painter->setBrush(m_liveAccentColor);
      p_painter->drawRoundedRect(box, radius, radius);
      QPen checkPen(Qt::white, qMax(2.0, side * 0.13), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
      p_painter->setPen(checkPen);
      p_painter->drawLine(QPointF(box.left() + side * 0.24, box.top() + side * 0.52),
                          QPointF(box.left() + side * 0.44, box.top() + side * 0.72));
      p_painter->drawLine(QPointF(box.left() + side * 0.44, box.top() + side * 0.72),
                          QPointF(box.left() + side * 0.77, box.top() + side * 0.30));
    } else {
      p_painter->setPen(QPen(m_liveMutedColor, 1.5));
      p_painter->setBrush(Qt::NoBrush);
      p_painter->drawRoundedRect(box.adjusted(0.75, 0.75, -0.75, -0.75), radius, radius);
    }
    p_painter->restore();
    return;
  }

  if (p_marker.m_kind == ConcealKind::InlineImage) {
    const QPixmap *image = m_resourceMgr->findImage(p_marker.m_imageName);
    if (!image) {
      return;
    }
    QRectF target = p_marker.m_rect.translated(p_offset).adjusted(2.0, 0.0, -2.0, 0.0);
    const QSizeF imgSize = image->deviceIndependentSize();
    if (imgSize.width() > 0 && imgSize.height() > 0) {
      QSizeF scaled = imgSize;
      scaled.scale(target.size(), Qt::KeepAspectRatio);
      target = QRectF(target.left() + (target.width() - scaled.width()) / 2.0,
                      target.center().y() - scaled.height() / 2.0, scaled.width(), scaled.height());
    }
    if (p_marker.m_backgroundColor.isValid()) {
      p_painter->fillRect(target, p_marker.m_backgroundColor);
    }
    p_painter->save();
    p_painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
    p_painter->drawPixmap(target, *image, QRectF(image->rect()));
    p_painter->restore();
    return;
  }

  if (!p_marker.m_layout) {
    return;
  }
  const int markerLen = p_marker.m_layout->text().size();
  QVector<QTextLayout::FormatRange> markerSelections;
  for (const auto &selection : p_selections) {
    if (selection.length > 0 && selection.start < p_marker.m_hiddenEnd &&
        qint64(selection.start) + selection.length > p_marker.m_hiddenStart) {
      markerSelections.append({0, markerLen, selection.format});
    }
  }
  p_marker.m_layout->draw(p_painter, p_offset + p_marker.m_rect.topLeft(), markerSelections,
                          p_clip.isValid() ? p_clip : QRectF());
}

void TextDocumentLayout::queueConcealRelayout(const QTextBlock &p_block) {
  if (m_applyingConfig) return; // The final layout includes every block.
  if (!m_pendingConcealBlocks.contains(p_block)) {
    m_pendingConcealBlocks.append(p_block);
  }
  if (isBusy()) {
    requestIdleNotification();
  }
}

void TextDocumentLayout::flushConcealRelayout() {
  if (m_pendingConcealBlocks.isEmpty()) {
    return;
  }
  if (isBusy()) {
    requestIdleNotification();
    return;
  }
  PassGuard pass(this);
  OrderedIntSet blocks;
  for (const auto &block : m_pendingConcealBlocks) {
    if (block.isValid()) {
      blocks.insert(block.blockNumber(), QMapDummyValue());
    }
  }
  m_pendingConcealBlocks.clear();
  if (!blocks.isEmpty()) {
    relayout(blocks);
  }
}

void TextDocumentLayout::invalidateConcealRanges(const QTextBlock &p_block) {
  auto data = BlockLayoutData::get(p_block);
  if (!data->m_concealedRanges.isEmpty() && data->m_concealRevision != p_block.revision()) {
    data->m_concealedRanges.clear();
    data->m_concealRevision = -1;
    m_concealBlocks.removeAll(p_block);
  }
}

void TextDocumentLayout::setListItemRanges(TimeStamp p_timeStamp,
                                           const QVector<md::ListItemRange> &p_ranges) {
  if (p_timeStamp < m_listItemTimeStamp ||
      (p_timeStamp == m_listItemTimeStamp && m_listItemRanges.constData() == p_ranges.constData() &&
       m_listItemRanges.size() == p_ranges.size())) {
    return;
  }
  const bool wasVisible =
      (m_listGuideForeground.isValid() && !m_listItemRanges.isEmpty()) || m_activeListItem >= 0;
  m_listItemTimeStamp = p_timeStamp;
  m_listItemRanges = p_ranges;
  m_activeListItem = m_activeListBackground.isValid() ? listItemAtPosition(m_listItemCursor) : -1;
  if (wasVisible || (m_listGuideForeground.isValid() && !m_listItemRanges.isEmpty()) ||
      m_activeListItem >= 0) {
    emit update();
  }
}

void TextDocumentLayout::setListItemDecorationColors(const QColor &p_guideForeground,
                                                     const QColor &p_activeBackground) {
  if (p_guideForeground == m_listGuideForeground && p_activeBackground == m_activeListBackground) {
    return;
  }
  const bool guidesChanged =
      p_guideForeground != m_listGuideForeground && !m_listItemRanges.isEmpty();
  const int oldActive = m_activeListItem;
  const bool backgroundChanged = p_activeBackground != m_activeListBackground;
  m_listGuideForeground = p_guideForeground;
  m_activeListBackground = p_activeBackground;
  if (backgroundChanged) {
    m_activeListItem = p_activeBackground.isValid() ? listItemAtPosition(m_listItemCursor) : -1;
  }
  if (guidesChanged || (backgroundChanged && (oldActive >= 0 || m_activeListItem >= 0))) {
    emit update();
  }
}

void TextDocumentLayout::setListItemCursorPosition(int p_position) {
  if (m_listItemCursor == p_position) {
    return;
  }
  m_listItemCursor = p_position;
  if (!m_activeListBackground.isValid()) {
    return;
  }
  const int active = listItemAtPosition(p_position);
  if (active != m_activeListItem) {
    m_activeListItem = active;
    emit update();
  }
}

int TextDocumentLayout::listItemAtPosition(int p_position) const {
  if (p_position < 0 || m_listItemRanges.isEmpty()) {
    return -1;
  }
  const auto block = document()->findBlock(p_position);
  if (!block.isValid()) {
    return -1;
  }
  const int blockNumber = block.blockNumber();
  const int column = p_position - block.position();
  const auto next = std::upper_bound(m_listItemRanges.cbegin(), m_listItemRanges.cend(), column,
                                     [blockNumber](int p_column, const md::ListItemRange &p_range) {
                                       return blockNumber < p_range.m_startBlock ||
                                              (blockNumber == p_range.m_startBlock &&
                                               p_column < p_range.m_markerStart);
                                     });
  int item = static_cast<int>(next - m_listItemRanges.cbegin()) - 1;
  while (item >= 0) {
    const auto &range = m_listItemRanges.at(item);
    if (range.m_startBlock <= blockNumber && blockNumber <= range.m_endBlock &&
        (blockNumber > range.m_startBlock || column >= range.m_markerStart)) {
      return item;
    }
    item = range.m_parent;
  }
  return -1;
}

static void fillBackground(QPainter *p_painter, const QRectF &p_rect, QBrush p_brush,
                           QRectF p_gradientRect = QRectF()) {
  p_painter->save();
  if (p_brush.style() >= Qt::LinearGradientPattern &&
      p_brush.style() <= Qt::ConicalGradientPattern) {
    if (!p_gradientRect.isNull()) {
      QTransform m = QTransform::fromTranslate(p_gradientRect.left(), p_gradientRect.top());
      m.scale(p_gradientRect.width(), p_gradientRect.height());
      p_brush.setTransform(m);
      const_cast<QGradient *>(p_brush.gradient())->setCoordinateMode(QGradient::LogicalMode);
    }
  } else {
    p_painter->setBrushOrigin(p_rect.topLeft());
  }

  p_painter->fillRect(p_rect, p_brush);
  p_painter->restore();
}

void TextDocumentLayout::blockRangeFromRect(const QRectF &p_rect, int &p_first, int &p_last) const {
  if (p_rect.isNull()) {
    p_first = 0;
    p_last = document()->blockCount() - 1;
    return;
  }

  p_first = -1;
  p_last = document()->blockCount() - 1;
  qreal y = p_rect.y();
  QTextBlock block = document()->firstBlock();
  while (block.isValid()) {
    auto info = BlockLayoutData::get(block);
    Q_ASSERT(info->hasOffset());

    if (info->top() == y || (info->top() < y && info->bottom() >= y)) {
      p_first = block.blockNumber();
      break;
    }

    block = block.next();
  }

  if (p_first == -1) {
    p_last = -1;
    return;
  }

  y += p_rect.height();
  while (block.isValid()) {
    auto info = BlockLayoutData::get(block);
    Q_ASSERT(info->hasOffset());

    if (info->bottom() > y) {
      p_last = block.blockNumber();
      break;
    }

    block = block.next();
  }
}

void TextDocumentLayout::blockRangeFromRectBS(const QRectF &p_rect, int &p_first,
                                              int &p_last) const {
  if (p_rect.isNull()) {
    p_first = 0;
    p_last = document()->blockCount() - 1;
    return;
  }

  p_first = findBlockByPosition(p_rect.topLeft());
  if (p_first == -1) {
    p_last = -1;
    return;
  }

  qreal y = p_rect.bottom();
  QTextBlock block = document()->findBlockByNumber(p_first);
  auto info = BlockLayoutData::get(block);
  if (realEqual(info->top(), p_rect.top()) && p_first > 0) {
    --p_first;
  }

  p_last = document()->blockCount() - 1;
  while (block.isValid()) {
    auto tinfo = BlockLayoutData::get(block);
    if (!tinfo->hasOffset()) {
      qWarning() << "block without offset" << block.blockNumber() << tinfo->m_offset
                 << tinfo->m_rect << tinfo->m_rect.isNull();
    }

    Q_ASSERT(tinfo->hasOffset());

    if (tinfo->bottom() > y) {
      p_last = block.blockNumber();
      break;
    }

    block = block.next();
  }
}

int TextDocumentLayout::findBlockByPosition(const QPointF &p_point) const {
  QTextDocument *doc = document();
  int first = 0, last = doc->blockCount() - 1;
  qreal y = p_point.y();
  while (first <= last) {
    int mid = (first + last) / 2;
    QTextBlock blk = doc->findBlockByNumber(mid);
    auto info = BlockLayoutData::get(blk);
    if (!info) {
      return -1;
    }

    Q_ASSERT(info->hasOffset());
    if (info->top() <= y && info->bottom() > y) {
      // Found it.
      return mid;
    } else if (info->top() > y) {
      last = mid - 1;
    } else {
      first = mid + 1;
    }
  }

  QTextBlock blk = doc->lastBlock();
  auto info = BlockLayoutData::get(blk);
  if (y >= info->bottom()) {
    return blk.blockNumber();
  }

  return 0;
}

TextDocumentLayout::ListGuideAnchor TextDocumentLayout::listGuideAnchor(int p_item) const {
  const auto &range = m_listItemRanges.at(p_item);
  const auto block = document()->findBlockByNumber(range.m_startBlock);
  if (!block.isValid() || !block.isVisible()) {
    return {};
  }
  const auto blockData = dynamic_cast<TextBlockData *>(block.userData());
  if (!blockData) {
    return {};
  }
  const auto &data = blockData->getBlockLayoutData();
  const auto layout = block.layout();
  if (!data || !data->hasOffset() || !layout || !layout->preeditAreaText().isEmpty()) {
    return {};
  }
  const int start = range.m_markerStart;
  const int end = range.m_markerEnd;
  if (start < 0 || end <= start || end >= block.length()) {
    return {};
  }
  const auto line = layout->lineForTextPosition(start);
  if (!line.isValid() || end - 1 >= line.textStart() + line.textLength()) {
    return {};
  }
  return {(line.cursorToX(start) + line.cursorToX(end)) / 2,
          data->m_offset + line.y() + line.height(), true};
}

qreal TextDocumentLayout::listDecorationBottom(const QTextBlock &p_block,
                                               const BlockLayoutData &p_data) const {
  qreal bottom = 0;
  const auto layout = p_block.layout();
  for (int i = 0; i < layout->lineCount(); ++i) {
    const auto line = layout->lineAt(i);
    bottom = qMax(bottom, line.y() + line.height());
  }
  for (const auto &image : p_data.m_images) {
    bottom = qMax(bottom, image.m_rect.bottom());
  }
  for (const auto &widget : p_data.m_widgets) {
    bottom = qMax(bottom, widget.m_rect.bottom());
  }
  return qMin(p_data.bottom(), p_data.m_offset + bottom);
}

void TextDocumentLayout::drawActiveListItemBackground(QPainter *p_painter,
                                                      const QTextBlock &p_block,
                                                      const BlockLayoutData &p_data,
                                                      const QRectF &p_clip) const {
  const auto &range = m_listItemRanges.at(m_activeListItem);
  const int number = p_block.blockNumber();
  if (number < range.m_startBlock || number > range.m_endBlock ||
      p_block.layout()->preeditAreaText().size() > 0) {
    return;
  }
  const qreal width =
      document()->pageSize().width() <= 0 ? m_width - 2 * m_margin : availableContentWidth();
  if (width <= 0) {
    return;
  }
  const qreal bottom =
      number == range.m_endBlock ? listDecorationBottom(p_block, p_data) : p_data.bottom();
  QRectF band(m_margin, p_data.top(), width, bottom - p_data.top());
  if (!p_clip.isNull()) {
    band = band.intersected(p_clip);
  }
  if (!band.isEmpty()) {
    p_painter->fillRect(band, m_activeListBackground);
  }
}

void TextDocumentLayout::drawListItemGuides(QPainter *p_painter, const QTextBlock &p_block,
                                            const BlockLayoutData &p_data,
                                            const QVector<ActiveListGuide> &p_active,
                                            const QRectF &p_clip) const {
  const auto layout = p_block.layout();
  if (p_active.isEmpty() || !m_listGuideForeground.isValid() ||
      !layout->preeditAreaText().isEmpty()) {
    return;
  }
  const auto transform = p_painter->deviceTransform();
  bool invertible = false;
  const auto inverse = transform.inverted(&invertible);
  if (!invertible) {
    return;
  }
  // A cosmetic guide occupies one device pixel, not two logical pixels.
  const qreal halfPixel = (qAbs(inverse.m11()) + qAbs(inverse.m21())) / 2;

  // Runs are cached per visual line for all the guides crossing this block.
  // Document-backed QTextLayout::text() may be empty; query only the
  // characters needed for occlusion, without copying the block or document.
  struct WhitespaceRun {
    int m_start;
    int m_end;
    qreal m_left;
    qreal m_right;
    bool m_contiguous;
  };
  const auto doc = document();
  const int blockStart = p_block.position();
  const int blockLength = p_block.length() - 1;
  QVector<QVector<WhitespaceRun>> whitespace(layout->lineCount());
  QVector<QPair<qreal, qreal>> excluded;
  excluded.reserve(layout->lineCount() + p_data.m_images.size() + p_data.m_widgets.size());

  p_painter->save();
  p_painter->setRenderHint(QPainter::Antialiasing, false);
  QPen pen(m_listGuideForeground);
  pen.setWidth(0);
  pen.setCosmetic(true);
  pen.setStyle(Qt::SolidLine);
  pen.setCapStyle(Qt::FlatCap);
  p_painter->setPen(pen);

  for (const auto &guide : p_active) {
    if (!guide.m_anchor.m_valid) {
      continue;
    }
    const auto &range = m_listItemRanges.at(guide.m_item);
    qreal top = qMax(p_data.top(), guide.m_anchor.m_startY);
    qreal bottom = p_block.blockNumber() == range.m_endBlock ? listDecorationBottom(p_block, p_data)
                                                             : p_data.bottom();
    if (!p_clip.isNull()) {
      top = qMax(top, p_clip.top());
      bottom = qMin(bottom, p_clip.bottom());
    }
    if (bottom <= top) {
      continue;
    }
    auto devicePoint = transform.map(QPointF(guide.m_anchor.m_x, top));
    devicePoint.setX(std::floor(devicePoint.x()) + 0.5);
    const qreal x = inverse.map(devicePoint).x();
    if (!p_clip.isNull() && (x < p_clip.left() || x > p_clip.right())) {
      continue;
    }
    excluded.clear();
    for (int i = 0; i < layout->lineCount(); ++i) {
      const auto line = layout->lineAt(i);
      const qreal lineTop = p_data.m_offset + line.y();
      const qreal lineBottom = lineTop + line.height();
      if (lineBottom <= top || lineTop >= bottom) {
        continue;
      }
      const auto occupied = line.naturalTextRect();
      if (x + halfPixel <= occupied.left() || x - halfPixel >= occupied.right()) {
        continue;
      }
      bool clear = false;
      const int character = line.xToCursor(x, QTextLine::CursorOnCharacter);
      const int start = line.textStart();
      const int end = qMin(start + line.textLength(), blockLength);
      if (character >= start && character < end &&
          doc->characterAt(blockStart + character).isSpace()) {
        auto &runs = whitespace[i];
        const WhitespaceRun *run = nullptr;
        for (const auto &cached : runs) {
          if (character >= cached.m_start && character < cached.m_end) {
            run = &cached;
            break;
          }
        }
        if (!run) {
          int begin = character;
          int finish = character + 1;
          while (begin > start && doc->characterAt(blockStart + begin - 1).isSpace()) {
            --begin;
          }
          while (finish < end && doc->characterAt(blockStart + finish).isSpace()) {
            ++finish;
          }
          qreal previous = line.cursorToX(begin);
          qreal left = previous, right = previous;
          int direction = 0;
          bool contiguous = true;
          for (int c = begin + 1; c <= finish; ++c) {
            const qreal edge = line.cursorToX(c);
            const int step = edge > previous ? 1 : (edge < previous ? -1 : 0);
            if (direction && step && direction != step) {
              contiguous = false;
            }
            if (step) {
              direction = step;
            }
            left = qMin(left, edge);
            right = qMax(right, edge);
            previous = edge;
          }
          runs.append({begin, finish, left, right, contiguous});
          run = &runs.constLast();
        }
        clear = run->m_contiguous && x - halfPixel >= run->m_left && x + halfPixel <= run->m_right;
      }
      if (!clear) {
        excluded.append({lineTop, lineBottom});
      }
    }
    const auto excludePreview = [&](const QRectF &p_rect) {
      if (x >= p_rect.left() - halfPixel && x <= p_rect.right() + halfPixel) {
        excluded.append({p_data.m_offset + p_rect.top(), p_data.m_offset + p_rect.bottom()});
      }
    };
    for (const auto &image : p_data.m_images) {
      excludePreview(image.m_rect);
    }
    for (const auto &widget : p_data.m_widgets) {
      excludePreview(widget.m_rect);
    }
    std::sort(excluded.begin(), excluded.end());
    // Union the exclusions while drawing their complement, so adjacent free
    // bands become one segment rather than acquiring a cap at every line.
    for (const auto &interval : excluded) {
      if (interval.second <= top) {
        continue;
      }
      if (interval.first > top) {
        p_painter->drawLine(QPointF(x, top), QPointF(x, qMin(bottom, interval.first)));
      }
      top = qMax(top, interval.second);
      if (top >= bottom) {
        break;
      }
    }
    if (top < bottom) {
      p_painter->drawLine(QPointF(x, top), QPointF(x, bottom));
    }
  }
  p_painter->restore();
}

void TextDocumentLayout::draw(QPainter *p_painter, const PaintContext &p_context) {
  // Conservative: draw() emits nothing today, but it must never become a
  // window in which a widget can mutate the document.
  PassGuard pass(this);

  // Find out the blocks.
  int first, last;
  blockRangeFromRectBS(p_context.clip, first, last);
  if (first == -1) {
    return;
  }

  p_painter->setRenderHints(QPainter::SmoothPixmapTransform | QPainter::Antialiasing);

  QTextDocument *doc = document();
  QTextBlock block = doc->findBlockByNumber(first);
  // The left margin is already carried by the position of each QTextLine (see
  // layoutLines()) and by the image/marker rects, so the drawing offset must NOT
  // add it again. Adding it here would paint everything m_margin px to the right
  // of where blockBoundingRect() reports it, which makes the cursor rects Qt
  // computes (QWidgetTextControl::cursorRect()) miss the painted cursor column.
  // The drag&drop feedback cursor repaints exactly that unexpanded rect, so the
  // mismatch made the drop position cursor invisible (#2249).
  QPointF offset(0, 0);
  QTextBlock lastBlock = doc->findBlockByNumber(last);

  const bool guidesEnabled =
      !m_livePreviewEnabled && m_listGuideForeground.isValid() && !m_listItemRanges.isEmpty();
  QVector<ActiveListGuide> activeGuides;
  int nextItem = 0;
  if (guidesEnabled) {
    const auto next = std::lower_bound(m_listItemRanges.cbegin(), m_listItemRanges.cend(), first,
                                       [](const md::ListItemRange &p_range, int p_block) {
                                         return p_range.m_startBlock < p_block;
                                       });
    nextItem = static_cast<int>(next - m_listItemRanges.cbegin());
    for (int item = nextItem - 1; item >= 0; item = m_listItemRanges.at(item).m_parent) {
      if (m_listItemRanges.at(item).m_endBlock >= first) {
        activeGuides.append({item, listGuideAnchor(item)});
      }
    }
    std::reverse(activeGuides.begin(), activeGuides.end());
  }

  QPen oldPen = p_painter->pen();
  p_painter->setPen(p_context.palette.color(QPalette::Text));

  while (block.isValid()) {
    if (guidesEnabled) {
      const int blockNumber = block.blockNumber();
      while (!activeGuides.isEmpty() &&
             m_listItemRanges.at(activeGuides.constLast().m_item).m_endBlock < blockNumber) {
        activeGuides.removeLast();
      }
      while (nextItem < m_listItemRanges.size() &&
             m_listItemRanges.at(nextItem).m_startBlock <= blockNumber) {
        const auto &range = m_listItemRanges.at(nextItem);
        while (!activeGuides.isEmpty() && activeGuides.constLast().m_item != range.m_parent) {
          activeGuides.removeLast();
        }
        activeGuides.append({nextItem, listGuideAnchor(nextItem)});
        ++nextItem;
      }
    }
    auto info = BlockLayoutData::get(block);
    Q_ASSERT(info->hasOffset());

    // Position each block at the offset the rest of the layout publishes for
    // it - the same value blockBoundingRect() returns, and therefore the one
    // the line number border, the hit testing and the preview widget bands are
    // all placed from. Accumulating block heights here instead would make the
    // painted text drift away from all of them as soon as a single height
    // disagreed with the offset chain, drawing the source over the previews
    // until a scroll re-anchored the walk on another block.
    if (layoutGeometryLog().isDebugEnabled() && !realEqual(offset.y(), info->top()) &&
        block.blockNumber() != first) {
      qCDebug(layoutGeometryLog) << "block" << block.blockNumber() << "offset" << info->top()
                                 << "disagrees with the accumulated height chain" << offset.y()
                                 << "by" << (info->top() - offset.y());
    }

    offset.setY(info->top());

    const QRectF &rect = info->m_rect;
    QTextLayout *layout = block.layout();
    if (!block.isVisible() || info->m_liveCollapsed) {
      offset.ry() += rect.height();
      if (block == lastBlock) {
        break;
      }

      block = block.next();
      continue;
    }

    QTextBlockFormat blockFormat = block.blockFormat();
    QBrush bg = blockFormat.background();
    if (bg != Qt::NoBrush) {
      int x = offset.x();
      int y = offset.y();
      fillBackground(p_painter, rect.adjusted(x, y, x, y), bg);
    }

    if (!m_livePreviewEnabled && m_activeListBackground.isValid() && m_activeListItem >= 0) {
      drawActiveListItemBackground(p_painter, block, *info, p_context.clip);
    }
    if (guidesEnabled) {
      drawListItemGuides(p_painter, block, *info, activeGuides, p_context.clip);
    }

    if (!info->m_livePreviewOnly) {
      drawLivePreviewBlockDecor(p_painter, block, *info, offset, p_context.clip);

      auto selections = formatRangeFromSelection(block, p_context.selections);

      layout->draw(p_painter, offset, selections,
                   p_context.clip.isValid() ? p_context.clip : QRectF());

      for (const auto &marker : info->m_concealMarkers) {
        drawConcealMarker(p_painter, marker, offset, selections, p_context.clip);
      }
    }

    drawPreview(p_painter, block, offset);

    if (!m_livePreviewEnabled) {
      drawPreviewMarker(p_painter, block, offset);
    }

    // Draw the cursor.
    {
      int blpos = block.position();
      int bllen = block.length();
      bool drawCursor =
          p_context.cursorPosition >= blpos && p_context.cursorPosition < blpos + bllen;
      if (drawCursor || (p_context.cursorPosition < -1 && !layout->preeditAreaText().isEmpty())) {
        int cursorPosition = p_context.cursorPosition - blpos;
        if (p_context.cursorPosition < -1) {
          cursorPosition = layout->preeditAreaPosition() - (p_context.cursorPosition + 2);
        }

        layout->drawCursor(p_painter, offset, cursorPosition, m_cursorWidth);
      }
    }

    offset.ry() += rect.height();
    if (block == lastBlock) {
      break;
    }

    block = block.next();
  }

  p_painter->setPen(oldPen);
}

QVector<QTextLayout::FormatRange>
TextDocumentLayout::formatRangeFromSelection(const QTextBlock &p_block,
                                             const QVector<Selection> &p_selections) const {
  QVector<QTextLayout::FormatRange> ret;

  int blpos = p_block.position();
  int bllen = p_block.length();
  for (int i = 0; i < p_selections.size(); ++i) {
    const QAbstractTextDocumentLayout::Selection &range = p_selections.at(i);
    const int selStart = range.cursor.selectionStart() - blpos;
    const int selEnd = range.cursor.selectionEnd() - blpos;
    if (selStart < bllen && selEnd > 0 && selEnd > selStart) {
      QTextLayout::FormatRange o;
      o.start = selStart;
      o.length = selEnd - selStart;
      o.format = range.format;
      ret.append(o);
    } else if (!range.cursor.hasSelection() &&
               range.format.hasProperty(QTextFormat::FullWidthSelection) &&
               p_block.contains(range.cursor.position())) {
      // For full width selections we don't require an actual selection, just
      // a position to specify the line. that's more convenience in usage.
      QTextLayout::FormatRange o;
      QTextLine l = p_block.layout()->lineForTextPosition(range.cursor.position() - blpos);
      if (!l.isValid()) {
        qWarning() << "invalid layout lineForTextPosition" << p_block.blockNumber()
                   << range.cursor.position() << blpos;
        Q_ASSERT(false);
        continue;
      }
      o.start = l.textStart();
      o.length = l.textLength();
      if (o.start + o.length == bllen - 1) {
        ++o.length; // include newline
      }

      o.format = range.format;
      ret.append(o);
    }
  }

  return ret;
}

int TextDocumentLayout::hitTest(const QPointF &p_point, Qt::HitTestAccuracy p_accuracy) const {
  int bn = findBlockByPosition(p_point);
  if (bn == -1) {
    return -1;
  }

  QTextBlock block = document()->findBlockByNumber(bn);
  Q_ASSERT(block.isValid());
  QTextLayout *layout = block.layout();
  int off = 0;
  const auto data = BlockLayoutData::get(block);
  if (data->m_livePreviewOnly) {
    if (p_accuracy == Qt::ExactHit) {
      return -1;
    }
    md::LivePreviewBlockRange liveRange;
    if (m_livePreviewEnabled && isBlockInLivePreviewRange(bn, liveRange) &&
        isLiveRangeAlwaysCollapsed(liveRange)) {
      const QTextBlock prev = document()->findBlockByNumber(liveRange.m_startBlock - 1);
      const QTextBlock next = document()->findBlockByNumber(liveRange.m_endBlock + 1);
      const bool upperHalf = p_point.y() < data->top() + data->m_rect.height() / 2.0;
      if (upperHalf) {
        if (prev.isValid()) {
          return prev.position() + qMax(0, prev.length() - 1);
        }
        if (next.isValid()) {
          return next.position();
        }
      } else {
        if (next.isValid()) {
          return next.position();
        }
        if (prev.isValid()) {
          return prev.position() + qMax(0, prev.length() - 1);
        }
      }
    }
    return block.position();
  }
  QPointF pos = p_point - QPointF(0, data->top());
  const auto markerHit = [&](int p_line) {
    for (const auto &marker : data->m_concealMarkers) {
      if (marker.m_rect.contains(pos) &&
          layout->lineForTextPosition(marker.m_hiddenStart).lineNumber() == p_line) {
        if (p_accuracy == Qt::FuzzyHit) {
          const auto line = layout->lineAt(p_line);
          const bool rtl = line.cursorToX(marker.m_hiddenStart) > line.cursorToX(marker.m_hiddenEnd);
          const qreal dx = pos.x() - marker.m_rect.center().x();
          if (rtl ? dx < 0 : dx > 0) {
            return block.position() + marker.m_hiddenEnd;
          }
        }
        return block.position() + marker.m_hiddenStart;
      }
    }
    return -1;
  };
  if (p_accuracy == Qt::ExactHit) {
    for (int i = 0; i < layout->lineCount(); ++i) {
      QTextLine line = layout->lineAt(i);
      const QRectF lr = line.naturalTextRect();
      if (pos.x() > lr.left() && pos.x() < lr.right() && pos.y() > lr.top() &&
          pos.y() < lr.bottom()) {
        const int concealed = markerHit(i);
        return concealed >= 0
                   ? concealed
                   : block.position() + line.xToCursor(pos.x(), QTextLine::CursorOnCharacter);
      }
    }

    return -1;
  }

  // Resolve the line vertically. A block reserves m_leadingSpaceOfLine above
  // every line, so a point may land outside all natural text rects while still
  // being inside the block. In such a gap the x coordinate must still be
  // honored, otherwise the cursor collapses to the line boundary.
  const int lineCount = layout->lineCount();
  if (pos.y() < 0) {
    // Above the whole document. findBlockByPosition() falls back to the first
    // block here, so keep the block start instead of resolving horizontally.
    return block.position();
  }

  int targetLine = -1;
  for (int i = 0; i < lineCount; ++i) {
    QTextLine line = layout->lineAt(i);
    const QRectF lr = line.naturalTextRect();
    if (pos.y() >= lr.bottom()) {
      // Below this line. Keep looking at the following ones.
      continue;
    }

    targetLine = i;
    if (pos.y() < lr.top() && i > 0) {
      // Within the gap above this line. layoutLines() reserves
      // m_leadingSpaceOfLine there plus, when this line owns an inline
      // preview, the image space. Only the plain leading space is shared with
      // the previous line; image space stays with the line owning the image.
      const QTextLine prevLine = layout->lineAt(i - 1);
      const qreal reserved = line.y() - (prevLine.y() + prevLine.height());
      const QRectF prevRect = prevLine.naturalTextRect();
      if (reserved <= m_leadingSpaceOfLine + 1e-6 &&
          pos.y() - prevRect.bottom() < lr.top() - pos.y()) {
        targetLine = i - 1;
      }
    }

    break;
  }

  if (targetLine != -1) {
    const int concealed = markerHit(targetLine);
    if (concealed >= 0) {
      return concealed;
    }
    const auto line = layout->lineAt(targetLine);
    off = line.xToCursor(pos.x(), QTextLine::CursorBetweenCharacters);
    if (!data->m_positions.isEmpty()) {
      using Edge = ConcealPositionMap::Edge;
      const auto &map = data->m_positions;
      const int start = map.toSource(map.toDisplay(off, Edge::Start), Edge::Start);
      const int end = map.toSource(map.toDisplay(off, Edge::End), Edge::End);
      if (start != end) {
        const auto runs = line.glyphRuns(start, end - start);
        const bool rtl = runs.isEmpty() ? block.textDirection() == Qt::RightToLeft
                                        : runs.first().isRightToLeft();
        const qreal dx = pos.x() - line.cursorToX(off);
        off = (rtl ? dx < 0 : dx > 0) ? end : start;
      }
    }
  } else if (lineCount > 0) {
    // Below every line of the block, such as the preview image area. Keep the
    // cursor at the end of the block.
    const QTextLine line = layout->lineAt(lineCount - 1);
    off = line.textStart() + line.textLength();
  }

  return block.position() + off;
}

int TextDocumentLayout::pageCount() const { return 1; }

QSizeF TextDocumentLayout::documentSize() const { return QSizeF(m_width, m_height); }

QRectF TextDocumentLayout::frameBoundingRect(QTextFrame *p_frame) const {
  Q_UNUSED(p_frame);
  return QRectF(0, 0, qMax(document()->pageSize().width(), m_width), qreal(INT_MAX));
}

// Sometimes blockBoundingRect() may be called before documentChanged().
QRectF TextDocumentLayout::blockBoundingRect(const QTextBlock &p_block) const {
  if (!p_block.isValid()) {
    return QRectF();
  }
  PassGuard pass(const_cast<TextDocumentLayout *>(this));

  auto info = BlockLayoutData::get(p_block);
  if (!info->hasOffset()) {
    auto self = const_cast<TextDocumentLayout *>(this);
    const bool wasNull = info->isNull();
    if (wasNull) {
      self->layoutBlockAndUpdateOffset(p_block);
    } else {
      self->updateOffset(p_block);
    }

    qCDebug(layoutGeometryLog) << "lazy repair of block" << p_block.blockNumber()
                               << (wasNull ? "(relayout)" : "(offset only)") << "-> offset"
                               << info->m_offset << "height" << info->m_rect.height();

    // Both repairs move the offsets of the following blocks, and this entry
    // point is reached from painting and hit testing, which run no document
    // size pass afterwards. Without republishing here, the reserved bands move
    // with the text while the widgets stay behind and end up drawn on top of
    // the source. The emitter is a no-op when nothing actually moved.
    self->updateWidgetPreviewGeometry();
  }

  QRectF geo = info->m_rect.adjusted(0, info->m_offset, 0, info->m_offset);
  return geo;
}

void TextDocumentLayout::applyLayoutFormats(const QTextBlock &p_block, const Formats &p_formats) {
  auto *layout = p_block.layout();
  if (layout->formats() == p_formats) return;
  if (m_inDocumentChange) {
    queueConcealRelayout(p_block);
    return;
  }
  // Consume Qt's pending format notification now, so it cannot be folded into
  // the next text edit and invalidate unrelated blocks. This pass lays out the
  // formatted block itself.
  QScopedValueRollback<bool> setting(m_settingFormats, true);
  layout->setFormats(p_formats);
  document()->markContentsDirty(p_block.position(), p_block.length());
}

void TextDocumentLayout::documentChanged(int p_from, int p_charsRemoved, int p_charsAdded) {
  if (m_settingFormats) return;
  QScopedValueRollback<bool> changing(m_inDocumentChange, true);
  if (m_applyingConfig && p_charsRemoved == p_charsAdded && document()->blockCount() == m_blockCount) {
    return;
  }
  PassGuard pass(this);

  QTextDocument *doc = document();
  int newBlockCount = doc->blockCount();
  m_concealBlocks.erase(
      std::remove_if(m_concealBlocks.begin(), m_concealBlocks.end(),
                     [](const QTextBlock &p_block) { return !p_block.isValid(); }),
      m_concealBlocks.end());

  if (m_livePreviewEnabled && p_charsAdded != p_charsRemoved && !m_widgetPreviews.isEmpty()) {
    const int charDelta = p_charsAdded - p_charsRemoved;
    bool specUpdated = false;
    for (auto &spec : m_widgetPreviews) {
      if (spec.m_placement == PreviewPlacement::BlockAfterSource &&
          spec.m_alwaysCollapseInLivePreview && p_from >= spec.m_startPos &&
          p_from <= spec.m_endPos && p_charsAdded > 0) {
        spec.m_endPos = qBound(spec.m_startPos, spec.m_endPos + charDelta,
                               qMax(spec.m_startPos, doc->characterCount() - 1));
        specUpdated = true;
      } else if (spec.m_startPos >= p_from + p_charsRemoved) {
        spec.m_startPos += charDelta;
        spec.m_endPos += charDelta;
        specUpdated = true;
      }
    }
    if (specUpdated) {
      m_widgetPreviewMapDirty = true;
    }
  }

  if (m_livePreviewEnabled && newBlockCount != m_blockCount && m_blockCount > 0) {
    const int delta = newBlockCount - m_blockCount;
    const int pivot = doc->findBlock(p_from).blockNumber();
    if (pivot >= 0) {
      const int removedEnd = delta < 0 ? pivot - delta : pivot;
      const int oldFocusedBlock = m_liveFocusedPreviewBlock;
      if (oldFocusedBlock > removedEnd) {
        m_liveFocusedPreviewBlock =
            (oldFocusedBlock + delta >= 0 && oldFocusedBlock + delta < newBlockCount)
                ? (oldFocusedBlock + delta)
                : -1;
      }
      if (!m_liveBlockRanges.isEmpty()) {
        QVector<md::LivePreviewBlockRange> shifted;
        shifted.reserve(m_liveBlockRanges.size());
        for (auto r : m_liveBlockRanges) {
          if (r.m_endBlock < pivot) {
            shifted.append(r);
          } else if (r.m_startBlock > removedEnd) {
            r.m_startBlock += delta;
            r.m_endBlock += delta;
            r.m_previewBlock += delta;
            if (r.m_startBlock >= 0 && r.m_endBlock < newBlockCount) {
              shifted.append(r);
            }
          } else if (p_charsAdded > 0 && pivot >= r.m_startBlock && pivot <= r.m_endBlock &&
                     ((oldFocusedBlock >= r.m_startBlock && oldFocusedBlock <= r.m_endBlock) ||
                      isLiveRangeAlwaysCollapsed(r))) {
            // Keep an interactive table's source range collapsed across
            // in-place row insertions/deletions until the async re-parse lands.
            r.m_endBlock += delta;
            r.m_previewBlock += delta;
            if (r.m_endBlock >= r.m_startBlock && r.m_endBlock < newBlockCount) {
              shifted.append(r);
              if (oldFocusedBlock >= r.m_startBlock && oldFocusedBlock <= r.m_endBlock - delta) {
                m_liveFocusedPreviewBlock = r.m_previewBlock;
              }
            } else if (oldFocusedBlock >= r.m_startBlock) {
              m_liveFocusedPreviewBlock = -1;
            }
          }
        }
        m_liveBlockRanges = std::move(shifted);
        m_liveBlockToRange.clear();
        for (int i = 0; i < m_liveBlockRanges.size(); ++i) {
          const auto &r = m_liveBlockRanges.at(i);
          for (int bn = r.m_startBlock; bn <= r.m_endBlock; ++bn) {
            m_liveBlockToRange.insert(bn, i);
          }
        }
      }
      if (!m_liveBlockDecors.isEmpty()) {
        QHash<int, md::LivePreviewBlockDecor> shiftedDecors;
        shiftedDecors.reserve(m_liveBlockDecors.size());
        for (auto it = m_liveBlockDecors.cbegin(); it != m_liveBlockDecors.cend(); ++it) {
          auto d = it.value();
          if (d.m_blockNumber < pivot) {
            shiftedDecors.insert(d.m_blockNumber, d);
          } else if (d.m_blockNumber > removedEnd) {
            d.m_blockNumber += delta;
            if (d.m_blockNumber >= 0 && d.m_blockNumber < newBlockCount) {
              shiftedDecors.insert(d.m_blockNumber, d);
            }
          }
        }
        m_liveBlockDecors = std::move(shiftedDecors);
      }
      if (!m_liveBlockFormats.isEmpty()) {
        QHash<int, QVector<LiveFormatSpec>> shiftedFormats;
        shiftedFormats.reserve(m_liveBlockFormats.size());
        for (auto it = m_liveBlockFormats.cbegin(); it != m_liveBlockFormats.cend(); ++it) {
          if (it.key() < pivot) {
            shiftedFormats.insert(it.key(), it.value());
          } else if (it.key() > removedEnd) {
            const int target = it.key() + delta;
            if (target >= 0 && target < newBlockCount) {
              shiftedFormats.insert(target, it.value());
            }
          }
        }
        m_liveBlockFormats = std::move(shiftedFormats);
      }
    }
  }

  // Update the margin.
  m_margin = doc->documentMargin();

  int charsChanged = p_charsRemoved + p_charsAdded;

  QTextBlock changeStartBlock = doc->findBlock(p_from);
  // May be an invalid block.
  QTextBlock changeEndBlock;
  // Qt merges a text edit with the highlighter's whole-block invalidation.
  // The removed length is in the old document, not part of the new span.
  if (p_charsRemoved > 0 && newBlockCount == m_blockCount && changeStartBlock.isValid() &&
      changeStartBlock.position() == p_from && changeStartBlock.length() == p_charsAdded) {
    changeEndBlock = changeStartBlock;
  } else {
    changeEndBlock = doc->findBlock(p_from + charsChanged);
  }

  /*
  qDebug() << "documentChanged" << p_from << p_charsRemoved << p_charsAdded
           << m_blockCount << newBlockCount
           << changeStartBlock.blockNumber() << changeEndBlock.blockNumber();
  */

  bool needRelayout = true;
  if (changeStartBlock == changeEndBlock && newBlockCount == m_blockCount) {
    // Change single block internal only.
    QTextBlock block = changeStartBlock;
    if (block.isValid() && block.length()) {
      needRelayout = false;
      QRectF oldBr = blockBoundingRect(block);
      clearBlockLayout(block);
      layoutBlockAndUpdateOffset(block);
      QRectF newBr = blockBoundingRect(block);
      // Only one block is affected.
      if (newBr.height() == oldBr.height()) {
        // Update document size.
        updateDocumentSizeWithOneBlockChanged(block);

        emit updateBlock(block);
        return;
      }
    }
  }

  if (needRelayout) {
    QTextBlock block = changeStartBlock;
    do {
      clearBlockLayout(block);
      layoutBlock(block);
      if (block == changeEndBlock) {
        break;
      }

      block = block.next();
    } while (block.isValid());

    updateOffset(changeStartBlock);
  }

  m_blockCount = newBlockCount;

  updateDocumentSize();

  // TODO: Update the view of all the blocks after changeStartBlock.
  qreal offset = BlockLayoutData::get(changeStartBlock)->m_offset;
  emit update(QRectF(0., offset, 1000000000., 1000000000.));
}

// MUST layout out the block after clearBlockLayout().
// TODO: Do we need to clear all the offset after @p_block?
void TextDocumentLayout::clearBlockLayout(QTextBlock &p_block) {
  p_block.clearLayout();
  auto info = BlockLayoutData::get(p_block);
  m_concealGeometryChanged |= !info->m_concealMarkers.isEmpty();
  info->reset();
}

void TextDocumentLayout::layoutBlock(const QTextBlock &p_block) {
  QTextDocument *doc = document();
  Q_ASSERT(m_margin == doc->documentMargin());
  invalidateConcealRanges(p_block);

  if (!p_block.isVisible()) {
    // Invisible (folded) blocks get zero height but non-null rect to preserve
    // BlockLayoutData sentinel semantics (isNull() checks width AND height).
    QTextLayout *tl = p_block.layout();
    applyLayoutFormats(p_block, sourceFormats(tl));
    tl->beginLayout();
    tl->endLayout();
    const_cast<QTextBlock &>(p_block).setLineCount(0);

    auto info = BlockLayoutData::get(p_block);
    info->reset();
    info->m_rect = QRectF(0, 0, m_margin * 2 + c_cursorGeometryWidth, 0);
    return;
  }

  QTextLayout *tl = p_block.layout();
  QTextOption option = doc->defaultTextOption();

  {
    auto direction = p_block.textDirection();
    option.setTextDirection(direction);

    auto alignment = option.alignment();
    QTextBlockFormat blockFormat = p_block.blockFormat();
    if (blockFormat.hasProperty(QTextFormat::BlockAlignment)) {
      alignment = blockFormat.alignment();
    }

    // For paragraph that are RTL, alignment is auto-reversed.
    option.setAlignment(QStyle::visualAlignment(direction, alignment));
  }

  tl->setTextOption(option);

  int extraMargin = 0;
  if (option.flags() & QTextOption::AddSpaceForLineAndParagraphSeparators) {
    QFontMetrics fm(p_block.charFormat().font());
    extraMargin += fm.horizontalAdvance(QChar(0x21B5));
  }

  qreal availableWidth = doc->pageSize().width();
  if (availableWidth <= 0) {
    availableWidth = qreal(INT_MAX);
  }

  availableWidth -= (2 * m_margin + extraMargin + m_cursorMargin + c_cursorGeometryWidth);

  bool previewOnly = false;
  if (m_livePreviewEnabled) {
    bool collapseBlock = false;
    md::LivePreviewBlockRange liveRange;
    if (isBlockInLivePreviewRange(p_block.blockNumber(), liveRange) &&
        isLiveRangeCollapsedAtCursor(liveRange, m_concealCursor)) {
      if (p_block.blockNumber() != liveRange.m_previewBlock) {
        collapseBlock = true;
      } else {
        previewOnly = true;
      }
    }
    if (!collapseBlock && !previewOnly) {
      const auto decorIt = m_liveBlockDecors.constFind(p_block.blockNumber());
      const bool cursorOnBlock =
          m_concealCursor >= p_block.position() &&
          m_concealCursor < p_block.position() + p_block.length();
      if (decorIt != m_liveBlockDecors.cend() && decorIt->m_hideBlock && !cursorOnBlock &&
          tl->preeditAreaText().isEmpty()) {
        collapseBlock = true;
      }
    }
    if (collapseBlock) {
      applyLayoutFormats(p_block, sourceFormats(tl));
      tl->beginLayout();
      QTextLine line = tl->createLine();
      if (line.isValid()) {
        line.setLineWidth(availableWidth);
        line.setPosition(QPointF(m_margin, 0));
      }
      tl->endLayout();
      const_cast<QTextBlock &>(p_block).setLineCount(tl->lineCount());

      auto info = BlockLayoutData::get(p_block);
      info->reset();
      info->m_liveCollapsed = true;
      info->m_rect = QRectF(0, 0, m_margin * 2 + c_cursorGeometryWidth, 0);
      return;
    }
  }

  QVector<Marker> markers;
  QVector<ImagePaintData> images;
  QVector<WidgetPaintData> widgets;
  QVector<Marker> widgetMarkers;

  if (previewOnly) {
    applyLayoutFormats(p_block, sourceFormats(tl));
    tl->beginLayout();
    QTextLine line = tl->createLine();
    if (line.isValid()) {
      line.setLineWidth(availableWidth);
      line.setPosition(QPointF(m_margin, 0));
    }
    tl->endLayout();
  } else {
    layoutLines(p_block, tl, markers, images, widgets, widgetMarkers, availableWidth, 0);
  }

  // Set this block's line count to its layout's line count.
  // That is one block may occupy multiple visual lines.
  const_cast<QTextBlock &>(p_block).setLineCount(p_block.isVisible() ? tl->lineCount() : 0);

  // Update the info about this block.
  finishBlockLayout(p_block, markers, images, widgets, widgetMarkers, previewOnly);
}

void TextDocumentLayout::updateOffsetBefore(const QTextBlock &p_block) {
  auto info = BlockLayoutData::get(p_block);
  Q_ASSERT(!info->isNull());

  const int blockNum = p_block.blockNumber();
  if (blockNum == 0) {
    info->m_offset = 0;
  } else {
    QTextBlock blk = p_block.previous();
    while (blk.isValid()) {
      auto pinfo = BlockLayoutData::get(blk);
      if (!pinfo->hasOffset()) {
        int num = blk.blockNumber();
        if (pinfo->isNull()) {
          layoutBlock(blk);
        }

        if (num == 0) {
          pinfo->m_offset = 0;
        } else {
          blk = blk.previous();
          continue;
        }
      }

      // Now we reach a block with offset.
      qreal offset = pinfo->bottom();
      blk = blk.next();
      while (blk.isValid() && blk.blockNumber() <= blockNum) {
        auto ninfo = BlockLayoutData::get(blk);
        Q_ASSERT(!ninfo->isNull());
        ninfo->m_offset = offset;
        offset = ninfo->bottom();
        blk = blk.next();
      }

      break;
    }

    Q_ASSERT(info->hasOffset());
  }
}

// NOTICE: It will skip non-layouted or offset-non-changed blocks.
// So if you relayout separated blocks, you need to updateOffsetAfter() for each
// of them.
void TextDocumentLayout::updateOffsetAfter(const QTextBlock &p_block) {
  auto info = BlockLayoutData::get(p_block);
  Q_ASSERT(info->hasOffset());
  qreal offset = info->bottom();
  QTextBlock blk = p_block.next();
  while (blk.isValid()) {
    auto ninfo = BlockLayoutData::get(blk);
    if (ninfo->isNull()) {
      break;
    }

    if (realEqual(ninfo->m_offset, offset)) {
      break;
    }

    ninfo->m_offset = offset;
    offset = ninfo->bottom();
    blk = blk.next();
  }
}

qreal TextDocumentLayout::layoutLines(const QTextBlock &p_block, QTextLayout *p_tl,
                                      QVector<Marker> &p_markers, QVector<ImagePaintData> &p_images,
                                      QVector<WidgetPaintData> &p_widgets,
                                      QVector<Marker> &p_widgetMarkers, qreal p_availableWidth,
                                      qreal p_height) {
  Q_ASSERT(p_block.isValid());

  // Handle block inline image.
  QVector<PreviewData *> previewData;
  const QVector<PreviewData *> *pPreviewData = nullptr;
  if (m_previewEnabled) {
    previewData = unclaimedPreviewData(p_block);
    for (auto data : previewData) {
      auto imageData = data ? data->getImageData() : nullptr;
      if (imageData && imageData->m_inline) {
        pPreviewData = &previewData;
        break;
      }
    }
  }

  // Interactive preview widgets placed above their visual line.
  QVector<const WidgetPreviewSpec *> inlineWidgets;
  QVector<bool> inlineWidgetPlaced;
  if (m_previewEnabled) {
    inlineWidgets = widgetSpecsForBlock(p_block, PreviewPlacement::InlineAboveLine);
    inlineWidgetPlaced.fill(false, inlineWidgets.size());
  }

  const int blockPos = p_block.position();

  auto info = BlockLayoutData::get(p_block);
  QVector<ConcealedRange> concealed;
  const bool cursorOnBlock =
      m_concealCursor >= blockPos && m_concealCursor < blockPos + p_block.length();
  if (p_tl->preeditAreaText().isEmpty()) {
    for (const auto &range : info->m_concealedRanges) {
      if (concealedAtCursor(p_block, range, m_concealCursor)) {
        concealed.append(range);
      }
    }
    // In Live Preview mode, replace inline math / inline image source spans
    // directly with their rendered pixmaps when the cursor is off this block.
    if (m_livePreviewEnabled && !cursorOnBlock && pPreviewData) {
      const QString blockText = p_block.text();
      QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, blockText);
      QVector<ConcealedRange> inlineImages;
      bool allReplaced = true;
      for (auto *pd : *pPreviewData) {
        const auto *img = pd ? pd->getImageData() : nullptr;
        if (!img || !img->m_inline) {
          continue;
        }
        const int s = img->m_startPos;
        const int e = img->m_endPos;
        bool ok = s >= 0 && e > s && e <= blockText.size() &&
                  m_resourceMgr->findImage(img->m_imageName) != nullptr &&
                  img->m_imageSize.width() > 0 && img->m_imageSize.height() > 0;
        if (ok) {
          finder.setPosition(s);
          ok = finder.isAtBoundary();
          if (ok) {
            finder.setPosition(e);
            ok = finder.isAtBoundary();
          }
        }
        if (ok) {
          ConcealedRange ir;
          ir.m_start = s;
          ir.m_end = e;
          ir.m_hiddenStart = s;
          ir.m_hiddenEnd = e;
          ir.m_kind = ConcealKind::InlineImage;
          ir.m_imageName = img->m_imageName;
          ir.m_imageSize = img->m_imageSize;
          if (img->m_backgroundColor != 0) {
            ir.m_backgroundColor = QColor(img->m_backgroundColor);
          }
          inlineImages.append(ir);
        } else {
          allReplaced = false;
        }
      }
      if (!inlineImages.isEmpty()) {
        // Drop any syntax conceal ranges that overlap an inline image span.
        concealed.erase(std::remove_if(concealed.begin(), concealed.end(),
                                       [&inlineImages](const ConcealedRange &r) {
                                         for (const auto &ir : inlineImages) {
                                           if (r.m_start < ir.m_end && r.m_end > ir.m_start) {
                                             return true;
                                           }
                                         }
                                         return false;
                                       }),
                        concealed.end());
        for (const auto &ir : inlineImages) {
          concealed.append(ir);
        }
        std::sort(concealed.begin(), concealed.end(),
                  [](const ConcealedRange &a, const ConcealedRange &b) {
                    return a.m_start != b.m_start ? a.m_start < b.m_start : a.m_end < b.m_end;
                  });
        // Ensure strictly disjoint ranges before assigning marker widths.
        QVector<ConcealedRange> disjoint;
        disjoint.reserve(concealed.size());
        for (const auto &r : concealed) {
          if (disjoint.isEmpty() || r.m_start >= disjoint.constLast().m_end) {
            disjoint.append(r);
          }
        }
        concealed = std::move(disjoint);
        if (allReplaced) {
          pPreviewData = nullptr;
        }
      }
    }
  }
  QVector<QTextLayout::FormatRange> extraFormats;
  if (m_livePreviewEnabled && !cursorOnBlock && p_tl->preeditAreaText().isEmpty()) {
    const auto fmtIt = m_liveBlockFormats.constFind(p_block.blockNumber());
    if (fmtIt != m_liveBlockFormats.cend()) {
      const bool dark = m_liveCodeBgColor.isValid() && m_liveCodeBgColor.lightness() < 128;
      const QColor linkColor(dark ? "#8cb4ff" : "#3567c7");
      const QFont defFont = document()->defaultFont();
      const qreal basePx = defFont.pixelSize() > 0
          ? static_cast<qreal>(defFont.pixelSize())
          : (defFont.pointSizeF() > 0 ? defFont.pointSizeF() * 96.0 / 72.0 : 16.0);
      extraFormats.reserve(fmtIt->size());
      for (const auto &spec : fmtIt.value()) {
        if (spec.m_start < 0 || spec.m_end <= spec.m_start || spec.m_end > p_block.length() - 1) {
          continue;
        }
        QTextLayout::FormatRange fr;
        fr.start = spec.m_start;
        fr.length = spec.m_end - spec.m_start;
        switch (spec.m_kind) {
        case md::LivePreviewFormatKind::Superscript:
          fr.format.setVerticalAlignment(QTextCharFormat::AlignSuperScript);
          break;
        case md::LivePreviewFormatKind::Subscript:
          fr.format.setVerticalAlignment(QTextCharFormat::AlignSubScript);
          break;
        case md::LivePreviewFormatKind::Kbd:
          fr.format.setFontFamilies({QStringLiteral("Liberation Mono"), QStringLiteral("monospace")});
          fr.format.setProperty(QTextFormat::FontPixelSize, qMax(11, qRound(basePx * 0.85)));
          fr.format.setForeground(QColor(dark ? "#e6edf3" : "#24292f"));
          fr.format.setBackground(Qt::NoBrush);
          break;
        case md::LivePreviewFormatKind::BareLink:
          fr.format.setForeground(linkColor);
          fr.format.setFontUnderline(true);
          break;
        case md::LivePreviewFormatKind::InlineCode:
          fr.format.setBackground(Qt::NoBrush);
          break;
        case md::LivePreviewFormatKind::Mark:
          fr.format.setBackground(Qt::NoBrush);
          break;
        case md::LivePreviewFormatKind::FootnoteRef:
          fr.format.setVerticalAlignment(QTextCharFormat::AlignSuperScript);
          fr.format.setForeground(linkColor);
          break;
        case md::LivePreviewFormatKind::Bold:
          fr.format.setFontWeight(QFont::Bold);
          break;
        case md::LivePreviewFormatKind::Italic:
          fr.format.setFontItalic(true);
          break;
        case md::LivePreviewFormatKind::Underline:
          fr.format.setFontUnderline(true);
          break;
        case md::LivePreviewFormatKind::Strike:
          fr.format.setFontStrikeOut(true);
          break;
        }
        extraFormats.append(fr);
      }
    }
  }
  auto formats = sourceFormats(p_tl);
  for (const auto &extra : extraFormats) {
    addOverlay(formats, extra.start, extra.length, extra.format);
  }
  prepareConcealment(p_block, concealed, m_concealFormat, paintDevice(), p_availableWidth,
                     formats, *info);
  applyLayoutFormats(p_block, formats);
  p_tl->beginLayout();

  const auto &markers = info->m_concealMarkers;
  int imgIdx = 0;
  while (true) {
    QTextLine line = p_tl->createLine();
    if (!line.isValid()) {
      break;
    }

    // Will introduce extra space on macOS.
    // line.setLeadingIncluded(true);
    line.setLineWidth(p_availableWidth);
    for (const auto &marker : markers) {
      const int end = line.textStart() + line.textLength();
      if (line.textStart() < marker.m_hiddenStart && end > marker.m_hiddenStart &&
          end < marker.m_hiddenEnd) {
        // Qt attaches trailing spaces and discretionary hyphens to the
        // preceding line. Keep their preceding grapheme with the marker.
        const int before = p_tl->previousCursorPosition(marker.m_hiddenStart);
        if (before > line.textStart()) {
          const qreal width = qAbs(line.cursorToX(before) - line.cursorToX(line.textStart()));
          line.setLineWidth(width);
        }
      }
    }
    p_height += m_leadingSpaceOfLine;

    if (pPreviewData) {
      QVector<const PreviewImageData *> images;
      QVector<QPair<qreal, qreal>> imageRange;
      qreal imgHeight =
          fetchInlineImagesForOneLine(*pPreviewData, &line, m_margin, imgIdx, images, imageRange);

      for (int i = 0; i < images.size(); ++i) {
        layoutInlineImage(images[i], p_height, imgHeight, imageRange[i].first, imageRange[i].second,
                          p_markers, p_images);
      }

      if (!images.isEmpty()) {
        p_height += imgHeight + c_markerThickness * 2 + c_imagePadding * 2;
      }
    }

    if (!inlineWidgets.isEmpty()) {
      // Reserve one shared band above this visual line for every widget
      // anchored to it, using the same ownership rule as
      // inlinePlacementWidth() so the measured and assigned widths agree.
      QVector<int> onThisLine;
      QVector<QPair<qreal, qreal>> spans;
      qreal bandHeight = 0;
      for (int i = 0; i < inlineWidgets.size(); ++i) {
        if (inlineWidgetPlaced[i]) {
          continue;
        }

        const auto *spec = inlineWidgets[i];
        qreal startX = 0;
        qreal endX = 0;
        if (!lineClaimsRange(line, spec->m_startPos - blockPos, spec->m_endPos - blockPos, false,
                             &startX, &endX)) {
          continue;
        }

        onThisLine.append(i);
        spans.append(QPair<qreal, qreal>(startX, endX));
        bandHeight = qMax(bandHeight, spec->m_height);
        inlineWidgetPlaced[i] = true;
      }

      if (!onThisLine.isEmpty() && bandHeight > 0) {
        p_height += c_widgetPreviewPadding;
        for (int i = 0; i < onThisLine.size(); ++i) {
          const auto *spec = inlineWidgets[onThisLine[i]];
          WidgetPaintData wpd;
          wpd.m_id = spec->m_id;
          const qreal spanWidth = spans[i].second - spans[i].first;
          wpd.m_rect = QRectF(spans[i].first, p_height + bandHeight - spec->m_height,
                              qMax<qreal>(0, spanWidth), spec->m_height);
          p_widgets.append(wpd);
        }
        p_height += bandHeight + c_widgetPreviewPadding;

        // Dashed marker right below the band, spanning the claimed text range,
        // mirroring what layoutInlineImage() does for inline images. The rects
        // above are already final, so the extra height must be added only now.
        const qreal mky = p_height + c_markerThickness;
        for (int i = 0; i < onThisLine.size(); ++i) {
          Marker mk;
          mk.m_start = QPointF(spans[i].first, mky);
          mk.m_end = QPointF(spans[i].second, mky);
          p_widgetMarkers.append(mk);
        }

        p_height += c_markerThickness * 2;
      }
    }

    line.setPosition(QPointF(m_margin, p_height));
    p_height += line.height();
  }

  p_tl->endLayout();
  positionMarkers(p_tl, *info);
  m_concealGeometryChanged |= !info->m_concealMarkers.isEmpty();

  return p_height;
}

void TextDocumentLayout::layoutInlineImage(const PreviewImageData *p_data, qreal p_heightInBlock,
                                           qreal p_imageSpaceHeight, qreal p_xStart, qreal p_xEnd,
                                           QVector<Marker> &p_markers,
                                           QVector<ImagePaintData> &p_images) {
  Marker mk;
  qreal mky = p_imageSpaceHeight + p_heightInBlock + c_imagePadding * 2 + c_markerThickness;
  mk.m_start = QPointF(p_xStart, mky);
  mk.m_end = QPointF(p_xEnd, mky);
  p_markers.append(mk);

  if (p_data) {
    QSize size = p_data->m_imageSize;
    scaleSize(size, p_xEnd - p_xStart, p_imageSpaceHeight);

    ImagePaintData ipd;
    ipd.m_name = p_data->m_imageName;
    ipd.m_rect = QRectF(
        QPointF(p_xStart, p_heightInBlock + c_imagePadding + p_imageSpaceHeight - size.height()),
        size);
    if (p_data->m_backgroundColor != 0) {
      ipd.m_backgroundColor = QColor(p_data->m_backgroundColor);
    }

    p_images.append(ipd);
  }
}

void TextDocumentLayout::finishBlockLayout(const QTextBlock &p_block,
                                           const QVector<Marker> &p_markers,
                                           const QVector<ImagePaintData> &p_images,
                                           const QVector<WidgetPaintData> &p_widgets,
                                           const QVector<Marker> &p_widgetMarkers,
                                           bool p_previewOnly) {
  Q_ASSERT(p_block.isValid());
  ImagePaintData ipd;
  QVector<WidgetPaintData> blockWidgets;
  auto info = BlockLayoutData::get(p_block);
  Q_ASSERT(info->isNull());
  auto concealMarkers = std::move(info->m_concealMarkers);
  auto positions = std::move(info->m_positions);
  info->reset();
  info->m_positions = std::move(positions);
  info->m_concealMarkers = std::move(concealMarkers);
  info->m_livePreviewOnly = p_previewOnly;
  info->m_rect = blockRectFromTextLayout(p_block, &ipd, &blockWidgets, p_previewOnly);
  Q_ASSERT(!info->m_rect.isNull());

  bool hasPreview = false;
  if (ipd.isValid()) {
    Q_ASSERT(p_markers.isEmpty());
    Q_ASSERT(p_images.isEmpty());
    info->m_images.append(ipd);
    hasPreview = true;
  } else if (!p_markers.isEmpty()) {
    info->m_markers = p_markers;
    info->m_images = p_images;
    hasPreview = true;
  }

  // Inline widget markers are independent of the painted image branches above,
  // so they are merged after the assertions on p_markers have been evaluated.
  info->m_markers += p_widgetMarkers;

  // Inline bands are reserved during line layout; block bands are appended
  // after the text.
  info->m_widgets = p_widgets;
  info->m_widgets += blockWidgets;

  // Add vertical marker for painted previews as well as interactive preview
  // widgets. info->m_rect.height() already covers the reserved widget bands.
  if (!m_livePreviewEnabled && (hasPreview || !info->m_widgets.isEmpty())) {
    // Fill the marker.
    // Stored in block coordinates, just like the line positions and the image
    // rects, so that draw() needs no horizontal offset.
    const qreal markerX = m_margin - 1;
    Marker mk;
    mk.m_start = QPointF(markerX, 0);
    mk.m_end = QPointF(markerX, info->m_rect.height());

    info->m_markers.append(mk);
  }
}

void TextDocumentLayout::updateDocumentSize() {
  PassGuard pass(this);

  QTextDocument *doc = document();

  qreal oldHeight = m_height;
  qreal oldWidth = m_width;

  // One forward walk which repairs and measures at the same time.
  //
  // A block can lose its offset when a relayout walk missed it - most visibly
  // when a nested document edit merged into the pending change triple, so
  // documentChanged() was handed a range which no longer described the edit.
  // Repairing in the same forward order the widths are sampled in is safe:
  // every predecessor already has an offset by the time a block is reached, so
  // updateOffsetBefore() never lays an earlier block out again and no width
  // sampled before it can go stale.
  //
  // The repair short-circuits on hasOffset(), so the normal case does no
  // layout work at all. It also converges in one pass: updateOffsetBefore()
  // lays out every null predecessor and leaves the block with an offset, and
  // where updateOffsetAfter() stops early at another null block, this same walk
  // reaches and repairs that block itself.
  int repaired = 0;
  int firstRepaired = -1;

  m_width = 0;
  QTextBlock blk = doc->firstBlock();
  while (blk.isValid()) {
    auto ninfo = BlockLayoutData::get(blk);
    if (!ninfo->hasOffset()) {
      if (firstRepaired < 0) {
        firstRepaired = blk.blockNumber();
      }
      ++repaired;

      if (ninfo->isNull()) {
        // Guarded by isNull(), so finishBlockLayout()'s own assertion holds.
        layoutBlock(blk);
      }

      // Both directions: updateOffsetBefore() alone would leave every later
      // block describing the pre-repair geometry.
      updateOffset(blk);
    }

    Q_ASSERT(ninfo->hasOffset());
    if (m_width < ninfo->m_rect.width()) {
      m_width = ninfo->m_rect.width();
      m_maximumWidthBlockNumber = blk.blockNumber();
    }

    blk = blk.next();
  }

  if (repaired > 0) {
    // One line per pass, not one per block: the degraded case is exactly the
    // one where many blocks are broken at once.
    qCWarning(layoutRepairLog) << "repaired" << repaired
                               << "block(s) which lost their layout offset, from block"
                               << firstRepaired;
  }

  // Sampled after the repair, from the block the walk left with a valid offset.
  m_height = BlockLayoutData::get(doc->lastBlock())->bottom();

  if (!realEqual(oldHeight, m_height) || !realEqual(oldWidth, m_width)) {
    emit documentSizeChanged(documentSize());
  }

  updateWidgetPreviewGeometry();
}

QRectF TextDocumentLayout::blockRectFromTextLayout(const QTextBlock &p_block,
                                                   ImagePaintData *p_image,
                                                   QVector<WidgetPaintData> *p_widgets,
                                                   bool p_previewOnly) {
  if (p_image) {
    *p_image = ImagePaintData();
  }

  QTextLayout *tl = p_block.layout();
  if (tl->lineCount() < 1) {
    return QRectF();
  }

  QRectF tlRect = tl->boundingRect();
  QRectF br = p_previewOnly ? QRectF(0, 0, 0, 0) : QRectF(QPointF(0, 0), tlRect.bottomRight());

  // Do not know why. Copied from QPlainTextDocumentLayout.
  if (!p_previewOnly && tl->lineCount() == 1) {
    br.setWidth(qMax(br.width(), tl->lineAt(0).naturalTextWidth()));
  }

  // Handle block non-inline image.
  if (m_previewEnabled) {
    const auto previewData = unclaimedPreviewData(p_block);
    if (previewData.size() == 1) {
      auto data = previewData.first();
      auto img = data ? data->getImageData() : nullptr;
      if (img && !img->m_inline) {
        int maximumWidth = static_cast<int>(
            p_previewOnly ? qMax(tlRect.width(), availableContentWidth()) : tlRect.width());
        int padding;
        QSize size;
        adjustImagePaddingAndSize(img, maximumWidth, padding, size);

        if (p_image) {
          p_image->m_name = img->m_imageName;
          p_image->m_rect =
              QRectF(padding + m_margin, br.height() + m_leadingSpaceOfLine + c_imagePadding,
                     size.width(), size.height());
          if (img->m_backgroundColor != 0) {
            p_image->m_backgroundColor = QColor(img->m_backgroundColor);
          }
        }

        int dw = padding + size.width() + m_margin - br.width();
        int dh = size.height() + m_leadingSpaceOfLine + c_imagePadding * 2;
        br.adjust(0, 0, dw > 0 ? dw : 0, dh);
      }
    }
  }

  // Reserve the band of every interactive preview widget anchored after this
  // block. Widths are clamped to the available content width.
  if (m_previewEnabled && p_widgets) {
    const auto specs = widgetSpecsForBlock(p_block, PreviewPlacement::BlockAfterSource);
    if (!specs.isEmpty()) {
      const qreal maxWidth = availableContentWidth();
      qreal y = br.height();
      qreal maxRight = 0;
      for (const auto *spec : specs) {
        qreal width = spec->m_width;
        if (maxWidth > 0) {
          width = qMin(width, maxWidth);
        }
        width = qMax<qreal>(0, width);
        const qreal height = qMax<qreal>(0, spec->m_height);

        y += c_widgetPreviewPadding;

        WidgetPaintData wpd;
        wpd.m_id = spec->m_id;
        wpd.m_rect = QRectF(m_margin, y, width, height);
        p_widgets->append(wpd);

        y += height;
        maxRight = qMax(maxRight, m_margin + width);
      }

      y += c_widgetPreviewPadding;
      br.setHeight(y);
      br.setWidth(qMax(br.width(), maxRight));
    }
  }

  if (p_previewOnly && br.isNull()) {
    br = QRectF(QPointF(0, 0), tlRect.bottomRight());
  }

  // Add the right margin. The left margin is already included in the bounding
  // rect, since every line is positioned at x == m_margin.
  br.adjust(0, 0, m_margin + c_cursorGeometryWidth, 0);

  // Add bottom margin.
  if (!p_block.next().isValid()) {
    br.adjust(0, 0, 0, m_margin);
  }

  return br;
}

void TextDocumentLayout::updateDocumentSizeWithOneBlockChanged(const QTextBlock &p_block) {
  PassGuard pass(this);

  auto info = BlockLayoutData::get(p_block);
  qreal width = info->m_rect.width();
  if (width > m_width) {
    m_width = width;
    m_maximumWidthBlockNumber = p_block.blockNumber();
    emit documentSizeChanged(documentSize());
  } else if (width < m_width && p_block.blockNumber() == m_maximumWidthBlockNumber) {
    // Shrink the longest block.
    updateDocumentSize();
    return;
  }

  updateWidgetPreviewGeometry();
}

void TextDocumentLayout::adjustImagePaddingAndSize(const PreviewImageData *p_data,
                                                   int p_maximumWidth, int &p_padding,
                                                   QSize &p_size) const {
  const int minimumImageWidth = 400;

  p_padding = p_data->m_padding;
  p_size = p_data->m_imageSize;

  if (!m_constrainPreviewWidthEnabled) {
    return;
  }

  int availableWidth = p_maximumWidth - p_data->m_padding;
  if (availableWidth < p_data->m_imageSize.width()) {
    // Need to resize the width.
    if (availableWidth >= minimumImageWidth) {
      p_size.scale(availableWidth, p_size.height(), Qt::KeepAspectRatio);
    } else {
      // Omit the padding.
      p_padding = 0;
      p_size.scale(p_maximumWidth, p_size.height(), Qt::KeepAspectRatio);
    }
  }
}

void TextDocumentLayout::drawPreview(QPainter *p_painter, const QTextBlock &p_block,
                                     const QPointF &p_offset) {
  const QVector<ImagePaintData> &images = BlockLayoutData::get(p_block)->m_images;
  if (images.isEmpty()) {
    return;
  }

  for (auto const &img : images) {
    const QPixmap *image = m_resourceMgr->findImage(img.m_name);
    if (!image) {
      continue;
    }

    QRect targetRect =
        img.m_rect.adjusted(p_offset.x(), p_offset.y(), p_offset.x(), p_offset.y()).toRect();

    // Qt do not render the background of some SVGs.
    // We add a forced background mechanism to complement this.
    if (img.hasForcedBackground()) {
      p_painter->fillRect(targetRect, img.m_backgroundColor);
    }

    p_painter->save();
    p_painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
    p_painter->drawPixmap(targetRect, *image);
    p_painter->restore();
  }
}

void TextDocumentLayout::drawPreviewMarker(QPainter *p_painter, const QTextBlock &p_block,
                                           const QPointF &p_offset) {
  const QVector<Marker> &markers = BlockLayoutData::get(p_block)->m_markers;
  if (markers.isEmpty()) {
    return;
  }

  QPen oldPen = p_painter->pen();
  QPen newPen(m_previewMarkerForeground, c_markerThickness, Qt::DashLine);
  p_painter->setPen(newPen);

  for (auto const &mk : markers) {
    p_painter->drawLine(mk.m_start + p_offset, mk.m_end + p_offset);
  }

  p_painter->setPen(oldPen);
}

void TextDocumentLayout::relayout() {
  if (m_applyingConfig) return;
  PassGuard pass(this);

  QTextDocument *doc = document();

  // Update the margin.
  m_margin = doc->documentMargin();

  QTextBlock block = doc->firstBlock();
  while (block.isValid()) {
    clearBlockLayout(block);
    layoutBlock(block);

    block = block.next();
  }

  updateOffset(doc->firstBlock());

  updateDocumentSize();

  emit update(QRectF(0., 0., 1000000000., 1000000000.));
}

void TextDocumentLayout::relayout(const OrderedIntSet &p_blocks) {
  if (m_applyingConfig) return;
  PassGuard pass(this);

  if (p_blocks.isEmpty()) {
    return;
  }

  OrderedIntSet expanded = p_blocks;
  if (m_livePreviewEnabled && !m_liveBlockToRange.isEmpty()) {
    for (auto bn = p_blocks.keyBegin(); bn != p_blocks.keyEnd(); ++bn) {
      md::LivePreviewBlockRange range;
      if (isBlockInLivePreviewRange(*bn, range)) {
        for (int b = range.m_startBlock; b <= range.m_endBlock; ++b) {
          expanded.insert(b, QMapDummyValue());
        }
      }
    }
  }

  QTextDocument *doc = document();

  // Need to relayout and update blocks in ascending order.
  QVector<QTextBlock> blocks;
  blocks.reserve(expanded.size());
  for (auto bn = expanded.keyBegin(); bn != expanded.keyEnd(); ++bn) {
    QTextBlock block = doc->findBlockByNumber(*bn);
    if (block.isValid()) {
      blocks.append(block);
      clearBlockLayout(block);
      layoutBlock(block);
    }
  }

  if (blocks.isEmpty()) {
    return;
  }

  // Need to update offset for each of these discontinuous blocks, because
  // the offset of the non-touched blocks may be the same but there are still
  // touched blocks after them.
  for (auto &blk : blocks) {
    updateOffset(blk);
  }

  updateDocumentSize();

  qreal offset = BlockLayoutData::get(blocks.first())->m_offset;
  emit update(QRectF(0., offset, 1000000000., 1000000000.));
}

qreal TextDocumentLayout::fetchInlineImagesForOneLine(const QVector<PreviewData *> &p_data,
                                                      const QTextLine *p_line, qreal p_margin,
                                                      int &p_index,
                                                      QVector<const PreviewImageData *> &p_images,
                                                      QVector<QPair<qreal, qreal>> &p_imageRange) {
  qreal maxHeight = 0;
  int start = p_line->textStart();
  int end = p_line->textLength() + start;

  for (int i = 0; i < p_data.size(); ++i) {
    auto data = p_data[i];
    auto img = data ? data->getImageData() : nullptr;
    if (!img || !img->m_inline) {
      continue;
    }

    if (img->m_startPos >= start && img->m_startPos < end) {
      // Start of a new image.
      qreal startX = p_line->cursorToX(img->m_startPos) + p_margin;
      qreal endX;
      if (img->m_endPos <= end) {
        // End an image.
        endX = p_line->cursorToX(img->m_endPos) + p_margin;
        p_images.append(img);
        p_imageRange.append(QPair<qreal, qreal>(startX, endX));

        QSize size = img->m_imageSize;
        scaleSize(size, endX - startX, c_maxInlineImageHeight);
        if (size.height() > maxHeight) {
          maxHeight = size.height();
        }

        // Image i has been drawn.
        p_index = i + 1;
      } else {
        // This image cross the line.
        endX = p_line->x() + p_line->width() + p_margin;
        if (end - img->m_startPos >= ((img->m_endPos - img->m_startPos) >> 1)) {
          // Put image at this side.
          p_images.append(img);
          p_imageRange.append(QPair<qreal, qreal>(startX, endX));

          QSize size = img->m_imageSize;
          scaleSize(size, endX - startX, c_maxInlineImageHeight);
          if (size.height() > maxHeight) {
            maxHeight = size.height();
          }

          // Image i has been drawn.
          p_index = i + 1;
        } else {
          // Just put a marker here.
          p_images.append(NULL);
          p_imageRange.append(QPair<qreal, qreal>(startX, endX));
        }

        break;
      }
    } else if (img->m_endPos > start && img->m_startPos < start) {
      qreal startX = p_line->x() + p_margin;
      qreal endX = img->m_endPos > end ? p_line->x() + p_line->width() + p_margin
                                       : p_line->cursorToX(img->m_endPos) + p_margin;
      if (p_index <= i) {
        // Image i has not been drawn. Draw it here.
        p_images.append(img);
        p_imageRange.append(QPair<qreal, qreal>(startX, endX));

        QSize size = img->m_imageSize;
        scaleSize(size, endX - startX, c_maxInlineImageHeight);
        if (size.height() > maxHeight) {
          maxHeight = size.height();
        }

        // Image i has been drawn.
        p_index = i + 1;
      } else {
        // Image i has been drawn. Just put a marker here.
        p_images.append(NULL);
        p_imageRange.append(QPair<qreal, qreal>(startX, endX));
      }

      if (img->m_endPos >= end) {
        break;
      }
    } else if (img->m_endPos <= start) {
      continue;
    } else {
      break;
    }
  }

  return maxHeight;
}

int TextDocumentLayout::getTextWidthWithinTextLine(const QTextLayout *p_layout, int p_pos,
                                                   int p_length) {
  QTextLine line = p_layout->lineForTextPosition(p_pos);
  Q_ASSERT(line.isValid());
  Q_ASSERT(p_pos + p_length <= line.textStart() + line.textLength());
  Q_ASSERT(p_pos + p_length >= 0);
  return qAbs(line.cursorToX(p_pos + p_length) - line.cursorToX(p_pos));
}

void TextDocumentLayout::updateBlockByNumber(int p_blockNumber) {
  if (p_blockNumber == -1) {
    return;
  }

  QTextBlock block = document()->findBlockByNumber(p_blockNumber);
  if (block.isValid()) {
    emit updateBlock(block);
  }
}

void TextDocumentLayout::scaleSize(QSize &p_size, int p_width, int p_height) {
  if (p_size.width() > p_width || p_size.height() > p_height) {
    p_size.scale(p_width, p_height, Qt::KeepAspectRatio);
  }
}

void TextDocumentLayout::setCursorWidth(int p_width) {
  if (m_cursorWidth == p_width) {
    return;
  }

  m_cursorWidth = p_width;
  emit update();
}

int TextDocumentLayout::cursorWidth() const { return m_cursorWidth; }

void TextDocumentLayout::layoutBlockAndUpdateOffset(const QTextBlock &p_block) {
  layoutBlock(p_block);
  updateOffset(p_block);
}

void TextDocumentLayout::updateOffset(const QTextBlock &p_block) {
  updateOffsetBefore(p_block);
  updateOffsetAfter(p_block);
}

void TextDocumentLayout::setPreviewMarkerForeground(const QColor &p_color) {
  m_previewMarkerForeground = p_color;
}

void TextDocumentLayout::setConstrainPreviewWidthEnabled(bool p_enabled) {
  if (m_constrainPreviewWidthEnabled == p_enabled) {
    return;
  }

  m_constrainPreviewWidthEnabled = p_enabled;
  relayout();
}

void TextDocumentLayout::setPreviewEnabled(bool p_enabled) {
  if (m_previewEnabled == p_enabled) {
    return;
  }

  m_previewEnabled = p_enabled;
  relayout();
}

qreal TextDocumentLayout::getLeadingSpaceOfLine() const { return m_leadingSpaceOfLine; }

void TextDocumentLayout::setLeadingSpaceOfLine(qreal p_leading) {
  if (p_leading >= 0) {
    m_leadingSpaceOfLine = p_leading;
  }
}

void TextDocumentLayout::ensureWidgetPreviewMap() {
  const int revision = document()->revision();
  if (!m_widgetPreviewMapDirty && revision == m_widgetPreviewMapRevision) {
    return;
  }

  m_widgetPreviewMapDirty = false;
  m_widgetPreviewMapRevision = revision;
  m_widgetPreviewsByBlock.clear();
  if (m_widgetPreviews.isEmpty()) {
    return;
  }

  for (int i = 0; i < m_widgetPreviews.size(); ++i) {
    const QTextBlock block = blockForSpec(m_widgetPreviews[i]);
    if (!block.isValid()) {
      continue;
    }

    m_widgetPreviewsByBlock[block.blockNumber()].append(i);
  }

  // Stack by source start, then type, then identity.
  const auto &specs = m_widgetPreviews;
  for (auto it = m_widgetPreviewsByBlock.begin(); it != m_widgetPreviewsByBlock.end(); ++it) {
    std::sort(it.value().begin(), it.value().end(), [&specs](int p_a, int p_b) {
      const auto &a = specs[p_a];
      const auto &b = specs[p_b];
      if (a.m_startPos != b.m_startPos) {
        return a.m_startPos < b.m_startPos;
      }
      if (a.m_typeOrder != b.m_typeOrder) {
        return a.m_typeOrder < b.m_typeOrder;
      }
      return a.m_id < b.m_id;
    });
  }
}

QVector<const TextDocumentLayout::WidgetPreviewSpec *>
TextDocumentLayout::widgetSpecsForBlock(const QTextBlock &p_block, PreviewPlacement p_placement) {
  QVector<const WidgetPreviewSpec *> result;
  if (m_widgetPreviews.isEmpty()) {
    return result;
  }

  ensureWidgetPreviewMap();

  auto it = m_widgetPreviewsByBlock.constFind(p_block.blockNumber());
  if (it == m_widgetPreviewsByBlock.constEnd()) {
    return result;
  }

  for (int idx : it.value()) {
    const auto &spec = m_widgetPreviews[idx];
    if (spec.m_placement == p_placement) {
      result.append(&spec);
    }
  }

  return result;
}

bool TextDocumentLayout::isPreviewClaimed(int p_start, int p_end, PreviewElementType p_type) const {
  for (const auto &claim : m_claimedPreviews) {
    if (claim.m_startPos >= p_end) {
      // Claims are sorted by start position.
      break;
    }

    if (claim.m_type == p_type && claim.m_endPos > p_start) {
      return true;
    }
  }

  return false;
}

// The painted preview sources map one to one onto the interactive element
// types; a Table claim has no painted counterpart and therefore suppresses
// nothing. The table itself lives in the header, so the folding provider's
// reverse lookup cannot drift away from this one.

QVector<PreviewData *> TextDocumentLayout::unclaimedPreviewData(const QTextBlock &p_block) const {
  const auto &data = BlockPreviewData::get(p_block)->getPreviewData();
  if (m_claimedPreviews.isEmpty()) {
    return data;
  }

  const int blockPos = p_block.position();
  QVector<PreviewData *> result;
  result.reserve(data.size());
  for (auto item : data) {
    auto image = item ? item->getImageData() : nullptr;
    PreviewElementType type = PreviewElementType::Image;
    if (image && previewSourceToElementType(item->source(), &type) &&
        isPreviewClaimed(blockPos + image->m_startPos, blockPos + image->m_endPos, type)) {
      continue;
    }

    result.append(item);
  }

  return result;
}

void TextDocumentLayout::setWidgetPreviews(const QVector<WidgetPreviewSpec> &p_specs) {
  PassGuard pass(this);

  if (m_widgetPreviews == p_specs) {
    return;
  }

  // Only the specs which actually changed can move any geometry, so relayout
  // their blocks instead of every block holding a reservation.
  OrderedIntSet affectedBlocks;
  collectSpecDeltaBlocks(m_widgetPreviews, p_specs, affectedBlocks);

  m_widgetPreviews = p_specs;
  m_widgetPreviewMapDirty = true;

  if (affectedBlocks.isEmpty()) {
    ensureWidgetPreviewMap();
    updateWidgetPreviewGeometry();
    return;
  }

  relayout(affectedBlocks);
}

// Both vectors are sorted by identity, so one merge walk yields the specs
// present in only one of them or differing between them.
void TextDocumentLayout::collectSpecDeltaBlocks(const QVector<WidgetPreviewSpec> &p_old,
                                                const QVector<WidgetPreviewSpec> &p_new,
                                                OrderedIntSet &p_blocks) {
  int oldIdx = 0;
  int newIdx = 0;
  while (oldIdx < p_old.size() || newIdx < p_new.size()) {
    if (newIdx >= p_new.size()) {
      collectBlocksForSpec(p_old[oldIdx++], p_blocks);
    } else if (oldIdx >= p_old.size()) {
      collectBlocksForSpec(p_new[newIdx++], p_blocks);
    } else if (p_old[oldIdx].m_id < p_new[newIdx].m_id) {
      collectBlocksForSpec(p_old[oldIdx++], p_blocks);
    } else if (p_new[newIdx].m_id < p_old[oldIdx].m_id) {
      collectBlocksForSpec(p_new[newIdx++], p_blocks);
    } else {
      if (p_old[oldIdx] != p_new[newIdx]) {
        collectBlocksForSpec(p_old[oldIdx], p_blocks);
        collectBlocksForSpec(p_new[newIdx], p_blocks);
      }
      ++oldIdx;
      ++newIdx;
    }
  }
}

QTextBlock TextDocumentLayout::blockForSpec(const WidgetPreviewSpec &p_spec) const {
  QTextDocument *doc = document();
  if (!doc) {
    return QTextBlock();
  }

  // BlockAfterSource anchors after the block containing endPos - 1.
  const int anchorPos = p_spec.m_placement == PreviewPlacement::BlockAfterSource
                            ? qMax(p_spec.m_startPos, p_spec.m_endPos - 1)
                            : p_spec.m_startPos;
  if (anchorPos < 0 || anchorPos > doc->characterCount() - 1) {
    return QTextBlock();
  }

  return doc->findBlock(anchorPos);
}

void TextDocumentLayout::collectBlocksForSpec(const WidgetPreviewSpec &p_spec,
                                              OrderedIntSet &p_blocks) {
  const QTextBlock block = blockForSpec(p_spec);
  if (block.isValid()) {
    p_blocks.insert(block.blockNumber(), QMapDummyValue());
  }
}

const QVector<TextDocumentLayout::WidgetPreviewSpec> &TextDocumentLayout::widgetPreviews() const {
  return m_widgetPreviews;
}

void TextDocumentLayout::setPreviewClaims(const QVector<PreviewClaim> &p_claims) {
  PassGuard pass(this);

  if (m_claimedPreviews == p_claims) {
    return;
  }

  // Only the blocks covered by the claim delta can change their painted
  // preview, so removing a claim restores the static fallback immediately
  // without relayouting every claimed block in the document.
  OrderedIntSet affectedBlocks;
  collectClaimDeltaBlocks(m_claimedPreviews, p_claims, affectedBlocks);

  m_claimedPreviews = p_claims;

  if (affectedBlocks.isEmpty()) {
    return;
  }

  relayout(affectedBlocks);
}

// Both vectors are sorted, so one merge walk yields the symmetric difference.
void TextDocumentLayout::collectClaimDeltaBlocks(const QVector<PreviewClaim> &p_old,
                                                 const QVector<PreviewClaim> &p_new,
                                                 OrderedIntSet &p_blocks) {
  int oldIdx = 0;
  int newIdx = 0;
  while (oldIdx < p_old.size() || newIdx < p_new.size()) {
    if (newIdx >= p_new.size()) {
      collectBlocksForClaim(p_old[oldIdx++], p_blocks);
    } else if (oldIdx >= p_old.size()) {
      collectBlocksForClaim(p_new[newIdx++], p_blocks);
    } else if (p_old[oldIdx] < p_new[newIdx]) {
      collectBlocksForClaim(p_old[oldIdx++], p_blocks);
    } else if (p_new[newIdx] < p_old[oldIdx]) {
      collectBlocksForClaim(p_new[newIdx++], p_blocks);
    } else {
      ++oldIdx;
      ++newIdx;
    }
  }
}

void TextDocumentLayout::collectBlocksForClaim(const PreviewClaim &p_claim,
                                               OrderedIntSet &p_blocks) {
  QTextDocument *doc = document();
  const int maxPos = doc->characterCount() - 1;
  const int start = qBound(0, p_claim.m_startPos, maxPos);
  const int end = qBound(start, p_claim.m_endPos, maxPos);
  QTextBlock block = doc->findBlock(start);
  while (block.isValid()) {
    p_blocks.insert(block.blockNumber(), QMapDummyValue());
    if (block.position() + block.length() > end) {
      break;
    }
    block = block.next();
  }
}

QRectF TextDocumentLayout::widgetPreviewRect(quint64 p_id) const {
  return m_widgetPreviewGeometry.value(p_id);
}

qreal TextDocumentLayout::availableContentWidth() const {
  const qreal pageWidth = document()->pageSize().width();
  if (pageWidth <= 0) {
    return 0;
  }

  return qMax<qreal>(0, pageWidth - (2 * m_margin + m_cursorMargin + c_cursorGeometryWidth));
}

QRectF TextDocumentLayout::sourceTextRect(int p_startPos, int p_endPos) const {
  QTextDocument *doc = document();
  if (p_startPos < 0 || p_endPos <= p_startPos) {
    return QRectF();
  }

  const int maxPos = doc->characterCount() - 1;
  if (p_startPos > maxPos) {
    return QRectF();
  }

  QRectF result;
  QTextBlock block = doc->findBlock(p_startPos);
  while (block.isValid() && block.position() < p_endPos) {
    if (!block.isVisible()) {
      block = block.next();
      continue;
    }

    auto info = BlockLayoutData::get(block);
    if (!info->hasOffset()) {
      block = block.next();
      continue;
    }

    QTextLayout *layout = block.layout();
    const int blockPos = block.position();
    const int localStart = qMax(0, p_startPos - blockPos);
    const int localEnd = qMin(block.length() - 1, p_endPos - blockPos);
    for (int i = 0; i < layout->lineCount(); ++i) {
      QTextLine line = layout->lineAt(i);
      const int lineStart = line.textStart();
      const int lineEnd = lineStart + line.textLength();
      if (lineEnd <= localStart || lineStart >= localEnd) {
        continue;
      }

      const qreal x1 = line.cursorToX(qMax(lineStart, localStart));
      const qreal x2 = line.cursorToX(qMin(lineEnd, localEnd));
      QRectF lineRect(qMin(x1, x2), line.y() + info->m_offset, qAbs(x2 - x1), line.height());
      result = result.isNull() ? lineRect : result.united(lineRect);
    }

    block = block.next();
  }

  return result;
}

bool TextDocumentLayout::lineClaimsRange(const QTextLine &p_line, int p_start, int p_end,
                                         bool p_positioned, qreal *p_startX, qreal *p_endX) const {
  const int lineStart = p_line.textStart();
  const int lineEnd = lineStart + p_line.textLength();
  if (p_end <= lineStart || p_start >= lineEnd) {
    return false;
  }

  const bool startsHere = p_start >= lineStart;
  const bool endsHere = p_end <= lineEnd;
  if (startsHere && !endsHere && lineEnd - p_start < ((p_end - p_start) >> 1)) {
    // The range crosses the line boundary and this side owns less than half of
    // it, so the following line claims it instead.
    return false;
  }

  // While the block is still being laid out QTextLine::x() is 0, so the
  // document margin has to be added by hand; on a finished layout
  // cursorToX() already carries it.
  const qreal margin = p_positioned ? 0 : m_margin;
  const qreal startX = (startsHere ? p_line.cursorToX(p_start) : p_line.x()) + margin;
  const qreal endX = (endsHere ? p_line.cursorToX(p_end) : p_line.x() + p_line.width()) + margin;

  if (p_startX) {
    *p_startX = startX;
  }
  if (p_endX) {
    *p_endX = qMax(startX, endX);
  }

  return true;
}

qreal TextDocumentLayout::inlinePlacementWidth(int p_startPos, int p_endPos) const {
  QTextDocument *doc = document();
  if (p_startPos < 0 || p_endPos <= p_startPos || p_startPos > doc->characterCount() - 1) {
    return 0;
  }

  QTextBlock block = doc->findBlock(p_startPos);
  if (!block.isValid() || !block.isVisible()) {
    return 0;
  }

  QTextLayout *layout = block.layout();
  const int blockPos = block.position();
  const int start = p_startPos - blockPos;
  const int end = p_endPos - blockPos;

  for (int i = 0; i < layout->lineCount(); ++i) {
    qreal startX = 0;
    qreal endX = 0;
    if (lineClaimsRange(layout->lineAt(i), start, end, true, &startX, &endX)) {
      return qMax<qreal>(0, endX - startX);
    }
  }

  return 0;
}

void TextDocumentLayout::updateWidgetPreviewGeometry() {
  // The emitter itself is guarded, not just its callers: setWidgetPreviews()'s
  // empty-delta path calls it directly, outside every other pass scope. This
  // is what makes "every widgetPreviewGeometryChanged() observes isBusy()"
  // true regardless of who called.
  PassGuard pass(this);

  QHash<quint64, QRectF> geometry;
  if (!m_widgetPreviews.isEmpty()) {
    ensureWidgetPreviewMap();

    QTextDocument *doc = document();
    for (auto it = m_widgetPreviewsByBlock.constBegin(); it != m_widgetPreviewsByBlock.constEnd();
         ++it) {
      QTextBlock block = doc->findBlockByNumber(it.key());
      if (!block.isValid() || !block.isVisible()) {
        qCDebug(layoutGeometryLog)
            << "  block" << it.key() << "holds a reservation but is"
            << (block.isValid() ? "folded" : "gone") << "- its widgets are unpublished";
        continue;
      }

      auto info = BlockLayoutData::get(block);
      if (!info->hasOffset() || info->m_widgets.isEmpty()) {
        qCDebug(layoutGeometryLog) << "  block" << it.key() << "holds a reservation but has"
                                   << (info->hasOffset() ? "no reserved band" : "no offset")
                                   << "- its widgets are unpublished";
        continue;
      }

      for (const auto &widget : info->m_widgets) {
        // The rects are already in block coordinates (the left margin is baked
        // into them, like the line positions), so only the vertical block
        // offset is applied here.
        const QRectF docRect = widget.m_rect.translated(0, info->m_offset);
        geometry.insert(widget.m_id, docRect);

        qCDebug(layoutGeometryLog)
            << "  widget" << widget.m_id << "block" << it.key() << "offset" << info->m_offset
            << "blockHeight" << info->m_rect.height() << "band" << widget.m_rect << "->" << docRect;
      }
    }
  }

  if (geometry == m_widgetPreviewGeometry) {
    qCDebug(layoutGeometryLog) << "widget geometry unchanged," << geometry.size() << "entry(ies)";
    return;
  }

  if (layoutGeometryLog().isDebugEnabled()) {
    for (auto it = geometry.constBegin(); it != geometry.constEnd(); ++it) {
      const auto oldIt = m_widgetPreviewGeometry.constFind(it.key());
      if (oldIt == m_widgetPreviewGeometry.constEnd()) {
        qCDebug(layoutGeometryLog) << "widget" << it.key() << "appeared at" << it.value();
      } else if (oldIt.value() != it.value()) {
        qCDebug(layoutGeometryLog)
            << "widget" << it.key() << "moved" << oldIt.value() << "->" << it.value();
      }
    }

    for (auto it = m_widgetPreviewGeometry.constBegin(); it != m_widgetPreviewGeometry.constEnd();
         ++it) {
      if (!geometry.contains(it.key())) {
        qCDebug(layoutGeometryLog) << "widget" << it.key() << "disappeared from" << it.value();
      }
    }
  }

  m_widgetPreviewGeometry = geometry;
  emit widgetPreviewGeometryChanged();
}
