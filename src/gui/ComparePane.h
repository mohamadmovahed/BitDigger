// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitSource.h"
#include "gui/BitView.h"

#include <QWidget>

#include <memory>
#include <vector>

class QLabel;
class QToolButton;

namespace bd {

/// Side-by-side compare: a second view of another tab next to the main view. Both scroll, zoom and move the
/// cursor together, and the bits that differ are highlighted in both.
class ComparePane : public QWidget {
    Q_OBJECT
public:
    ComparePane(BitView* primary, QWidget* parent = nullptr);

    /// Compares `primarySource` (shown in the main view) with `otherBase` read from bit `offset` on.
    void start(std::shared_ptr<const BitSource> primarySource, std::shared_ptr<const BitSource> otherBase,
               BitPos offset, BitTransform transform, const QString& title);
    void stop();
    bool active() const { return m_other != nullptr; }

    /// The tab shown on the right, as stored (before the offset and bit order are applied).
    const std::shared_ptr<const BitSource>& otherBase() const { return m_otherBase; }
    BitPos offset() const { return m_offset; }
    /// The main view now shows another tab, or the same one with another bit order / inversion.
    void setPrimarySource(std::shared_ptr<const BitSource> source, BitTransform transform);

    BitView* view() const { return m_view; }
    /// The bar with the name, the count and the buttons; placed above both views so their rows line up.
    QWidget* bar() const { return m_bar; }
    std::uint64_t differences() const { return m_count; }

    /// Differing runs in [from, to), as marks (used by both views).
    void provideMarks(BitPos from, BitPos to, std::vector<BitView::Mark>& out) const;

    /// Selects the next / previous run of differing bits after / before the cursor of the main view.
    bool nextDifference();
    bool previousDifference();

signals:
    void closeRequested();
    void message(const QString& text);

private:
    void rebuildOther(BitTransform transform);
    void recount();
    void copySettings(const BitView& from, BitView& to);
    void mirrorCursor(const BitView& from, BitView& to);
    void selectRun(BitPos start, BitPos end);

    BitView* m_primary;
    BitView* m_view;
    QWidget* m_bar;
    QLabel* m_label;
    QToolButton* m_prev;
    QToolButton* m_next;
    QString m_title;
    std::shared_ptr<const BitSource> m_primarySource;
    std::shared_ptr<const BitSource> m_otherBase;
    std::shared_ptr<const BitSource> m_other; ///< sliced and transformed
    BitPos m_offset = 0;
    std::uint64_t m_count = 0;
    bool m_counted = false;
    bool m_syncing = false;
};

} // namespace bd
