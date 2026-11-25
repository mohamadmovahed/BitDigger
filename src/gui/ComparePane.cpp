// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/ComparePane.h"

#include "core/Compare.h"
#include "gui/IndexBase.h"
#include "gui/Theme.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QScrollBar>
#include <QToolButton>
#include <QVBoxLayout>

namespace bd {

namespace {
/// Above this size the differing bits are not counted up front (it reads both sources completely).
constexpr std::uint64_t kCountLimitBits = std::uint64_t{2} << 33; // 2 GiB of bits = 256 MiB

const QColor kDiffColor(235, 40, 30, 150);
} // namespace

ComparePane::ComparePane(BitView* primary, QWidget* parent) : QWidget(parent), m_primary(primary) {
    setObjectName("comparePane");
    m_view = new BitView(this);
    m_view->setObjectName("compareView");
    m_bar = new QWidget(this);
    m_bar->setObjectName("compareBar");
    m_label = new QLabel(m_bar);
    m_label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto button = [this](const QString& icon, const QString& tip) {
        auto* b = new QToolButton(m_bar);
        b->setIcon(lineIcon(icon));
        b->setToolTip(tip);
        b->setAutoRaise(true);
        return b;
    };
    m_prev = button("previous", tr("Previous difference (Shift+F8)"));
    m_next = button("next", tr("Next difference (F8)"));
    QToolButton* close = button("close", tr("Close the side-by-side compare"));
    m_prev->setText(tr("Previous"));
    m_next->setText(tr("Next"));
    m_prev->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_next->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    connect(m_prev, &QToolButton::clicked, this, [this] { previousDifference(); });
    connect(m_next, &QToolButton::clicked, this, [this] { nextDifference(); });
    connect(close, &QToolButton::clicked, this, &ComparePane::closeRequested);

    auto* bar = new QHBoxLayout(m_bar);
    bar->setContentsMargins(6, 2, 2, 2);
    bar->addWidget(m_label, 1);
    bar->addWidget(m_prev);
    bar->addWidget(m_next);
    bar->addWidget(close);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_bar); // MainWindow moves it above both views
    layout->addWidget(m_view, 1);

    m_view->setMarkProvider([this](BitPos from, BitPos to, std::vector<BitView::Mark>& out) { provideMarks(from, to, out); });

    // Scroll, zoom and cursor follow each other (both ways); display settings follow the main view.
    auto guarded = [this](auto&& f) {
        if (!active() || m_syncing) return;
        m_syncing = true;
        f();
        m_syncing = false;
    };
    connect(m_primary, &BitView::topRowChanged, this, [this, guarded] { guarded([this] { m_view->scrollToRow(m_primary->topRow()); }); });
    connect(m_view, &BitView::topRowChanged, this, [this, guarded] { guarded([this] { m_primary->scrollToRow(m_view->topRow()); }); });
    connect(m_primary->horizontalScrollBar(), &QScrollBar::valueChanged, this,
            [this, guarded](int v) { guarded([this, v] { m_view->horizontalScrollBar()->setValue(v); }); });
    connect(m_view->horizontalScrollBar(), &QScrollBar::valueChanged, this,
            [this, guarded](int v) { guarded([this, v] { m_primary->horizontalScrollBar()->setValue(v); }); });
    connect(m_primary, &BitView::viewSettingsChanged, this, [this, guarded] { guarded([this] { copySettings(*m_primary, *m_view); }); });
    connect(m_view, &BitView::viewSettingsChanged, this, [this, guarded] {
        guarded([this] { // zooming on the right
            if (m_view->format() == DisplayFormat::Image) {
                m_primary->setPixelSize(m_view->pixelSize());
            } else {
                m_primary->setFont(m_view->font());
            }
            m_primary->scrollToRow(m_view->topRow());
            m_primary->horizontalScrollBar()->setValue(m_view->horizontalScrollBar()->value());
        });
    });
    connect(m_primary, &BitView::cursorChanged, this, [this, guarded] { guarded([this] { mirrorCursor(*m_primary, *m_view); }); });
    connect(m_view, &BitView::cursorChanged, this, [this, guarded] { guarded([this] { mirrorCursor(*m_view, *m_primary); }); });
}

void ComparePane::start(std::shared_ptr<const BitSource> primarySource, std::shared_ptr<const BitSource> otherBase,
                        BitPos offset, BitTransform transform, const QString& title) {
    m_primarySource = std::move(primarySource);
    m_otherBase = std::move(otherBase);
    m_offset = offset;
    m_title = title;
    m_syncing = true;
    rebuildOther(transform);
    copySettings(*m_primary, *m_view);
    m_syncing = false;
    show();
    m_bar->show();
}

void ComparePane::stop() {
    m_syncing = true;
    m_other.reset();
    m_otherBase.reset();
    m_primarySource.reset();
    m_view->setSource(nullptr);
    m_syncing = false;
    hide();
    m_bar->hide();
}

void ComparePane::setPrimarySource(std::shared_ptr<const BitSource> source, BitTransform transform) {
    if (!active()) {
        return;
    }
    m_primarySource = std::move(source);
    m_syncing = true;
    rebuildOther(transform);
    copySettings(*m_primary, *m_view);
    m_syncing = false;
}

void ComparePane::rebuildOther(BitTransform transform) {
    m_other = applyTransform(sliceSource(m_otherBase, m_offset), transform);
    m_view->setSource(m_other);
    m_view->scrollToRow(m_primary->topRow());
    recount();
}

void ComparePane::recount() {
    const std::uint64_t longest = std::max(m_primarySource ? m_primarySource->bitSize() : 0, m_other->bitSize());
    m_counted = m_primarySource && longest <= kCountLimitBits;
    m_count = m_counted ? countDifferences(*m_primarySource, *m_other) : 0;
    QString text = m_offset ? tr("Right: <b>%1</b> from bit %L2").arg(m_title.toHtmlEscaped()).arg(shownIndex(m_offset))
                            : tr("Right: <b>%1</b>").arg(m_title.toHtmlEscaped());
    if (m_counted) {
        text += m_count == 0 ? tr(" — identical") : tr(" — %Ln differing bit(s)", nullptr, static_cast<int>(std::min<std::uint64_t>(m_count, 2147483647)));
    }
    if (m_primarySource && m_primarySource->bitSize() != m_other->bitSize()) {
        text += tr(" (%L1 bits vs %L2 here)").arg(m_primarySource->bitSize()).arg(m_other->bitSize());
    }
    m_label->setText(text);
    m_label->setToolTip(tr("The bits that differ are highlighted in both views; bits past the end of the shorter data count as different."));
    m_prev->setEnabled(!m_counted || m_count > 0);
    m_next->setEnabled(!m_counted || m_count > 0);
    m_primary->refreshMarks();
    m_view->refreshMarks();
}

void ComparePane::provideMarks(BitPos from, BitPos to, std::vector<BitView::Mark>& out) const {
    if (!active() || !m_primarySource || (m_counted && m_count == 0)) {
        return;
    }
    std::vector<DiffRun> runs;
    differenceRuns(*m_primarySource, *m_other, from, to, runs);
    for (const DiffRun& r : runs) {
        out.push_back({r.start, r.length, kDiffColor, true});
    }
}

void ComparePane::copySettings(const BitView& from, BitView& to) {
    to.setFormat(from.format());
    to.setRowBits(from.rowBits());
    to.setShift(from.shift());
    to.setGroupBits(from.groupBits());
    to.setPixelBits(from.pixelBits());
    to.setPixelSize(from.pixelSize());
    to.setOneIsWhite(from.oneIsWhite());
    to.setBcdOptions(from.bcdOptions());
    to.setOffsetStyle(from.offsetStyle());
    if (to.font() != from.font()) {
        to.setFont(from.font());
    }
    to.scrollToRow(from.topRow());
    to.horizontalScrollBar()->setValue(from.horizontalScrollBar()->value());
}

void ComparePane::mirrorCursor(const BitView& from, BitView& to) {
    const BitSelection sel = from.selection();
    const std::uint64_t size = to.source() ? to.source()->bitSize() : 0;
    if (size == 0) {
        return;
    }
    if (sel.mode == SelectionMode::Linear && sel.end > sel.start + 1 && sel.start < size) {
        to.selectRange(sel.start, std::min(sel.end, size) - sel.start);
    } else {
        to.goTo(std::min(from.cursor(), size - 1));
    }
    to.scrollToRow(from.topRow());
}

void ComparePane::selectRun(BitPos start, BitPos end) {
    m_primary->selectRange(start, end - start); // the right side follows
    emit message(tr("Difference at bit %L1, %Ln bit(s)", nullptr, static_cast<int>(std::min<std::uint64_t>(end - start, 2147483647)))
                     .arg(shownIndex(start)));
}

namespace {
bool isDifferent(const BitSource& a, const BitSource& b, BitPos pos) {
    std::vector<DiffRun> runs;
    differenceRuns(a, b, pos, pos + 1, runs);
    return !runs.empty();
}
} // namespace

bool ComparePane::nextDifference() {
    if (!active() || !m_primarySource) return false;
    const BitPos cursor = m_primary->cursor();
    const BitPos from = isDifferent(*m_primarySource, *m_other, cursor) ? differenceRunEnd(*m_primarySource, *m_other, cursor) : cursor;
    const auto next = bd::nextDifference(*m_primarySource, *m_other, from);
    if (!next) {
        emit message(tr("No more differences after the cursor"));
        return false;
    }
    selectRun(*next, differenceRunEnd(*m_primarySource, *m_other, *next));
    return true;
}

bool ComparePane::previousDifference() {
    if (!active() || !m_primarySource) return false;
    const BitPos cursor = m_primary->cursor();
    const BitPos sel = m_primary->selectionStart();
    BitPos before = std::min(cursor, sel);
    if (isDifferent(*m_primarySource, *m_other, before)) {
        before = differenceRunStart(*m_primarySource, *m_other, before);
    }
    const auto prev = bd::previousDifference(*m_primarySource, *m_other, before);
    if (!prev) {
        emit message(tr("No more differences before the cursor"));
        return false;
    }
    selectRun(differenceRunStart(*m_primarySource, *m_other, *prev), *prev + 1);
    return true;
}

} // namespace bd
