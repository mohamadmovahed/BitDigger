// SPDX-License-Identifier: GPL-3.0-or-later
// Bit editing: edits change an editable copy of the data in memory, never the file.
#include "gui/MainWindow.h"

#include "core/Selection.h"
#include "gui/BitView.h"
#include "gui/ComparePane.h"
#include "gui/IndexBase.h"

#include <QAction>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollBar>
#include <QStatusBar>
#include <QTabBar>
#include <QThread>
#include <QVBoxLayout>

namespace bd {

EditableSource* MainWindow::currentEditable() const {
    if (m_current < 0 || m_current >= static_cast<int>(m_docs.size())) {
        return nullptr;
    }
    return m_docs[static_cast<std::size_t>(m_current)]->editable.get();
}

std::vector<DiffRun> MainWindow::selectedRanges() const {
    std::vector<DiffRun> ranges;
    if (!m_source) {
        return ranges;
    }
    const RowGeometry& g = m_view->geometry();
    const BitPos size = m_source->bitSize();
    for (const BitSelection& s : m_view->selections()) {
        if (m_view->extraSelectionCount() > 0 && !m_view->isRealSelection(s)) {
            continue; // the cursor left behind by Ctrl+click
        }
        forEachSegment(s, g, m_view->rowOrder().get(), [&](BitPos pos, std::uint64_t bits) {
            if (pos < size) ranges.push_back({pos, std::min(bits, size - pos)});
            return true;
        });
    }
    return mergeRanges(std::move(ranges));
}

bool MainWindow::applyEdit(const QString& label, const std::function<std::vector<BitEdit>(const BitSource&)>& make,
                           BitPos showAt, std::uint64_t showBits, bool keepSelection) {
    if (!m_source || m_current < 0) {
        return false;
    }
    if (jobRunning()) {
        statusBar()->showMessage(tr("A task is reading the data; wait for it or cancel it first"), 4000);
        return false;
    }
    if (m_entropyThread) {
        m_entropyThread->wait();
    }
    Document* d = m_docs[static_cast<std::size_t>(m_current)].get();
    if (!d->editable) {
        if (m_source->byteSize() > EditableSource::kMaxBytes) {
            QMessageBox::information(this, tr("Edit Bits"),
                                     tr("Editing works on a copy in memory, up to %L1 MiB. Copy a part of the data to a "
                                        "new tab first (Edit > Copy Selection to New Tab) and edit that.")
                                         .arg(EditableSource::kMaxBytes >> 20));
            return false;
        }
        // A new tab with an editable copy of the bits as shown, in the same place.
        const QString title = tr("%1 (edited)").arg(d->title);
        auto copy = std::make_shared<EditableSource>(*m_source, title.toStdString());
        QJsonObject view = viewState();
        view["lsbFirst"] = false;
        view["invert"] = false;
        const std::uint64_t top = m_view->topRow();
        const int scrollX = m_view->horizontalScrollBar()->value();
        auto doc = std::make_unique<Document>();
        doc->title = title;
        doc->origin = tr("Edited copy of %1; the original is not changed").arg(d->title);
        doc->base = copy;
        doc->editable = copy;
        doc->view = view;
        doc->bookmarks = m_bookmarks->bookmarks();
        doc->fields = m_fieldPanel->fields();
        addDocument(std::move(doc));
        m_view->scrollToRow(top);
        m_view->horizontalScrollBar()->setValue(scrollX);
        d = m_docs[static_cast<std::size_t>(m_current)].get();
        keepSelection = false; // the new tab starts without one
        statusBar()->showMessage(tr("Editing a copy in a new tab; the original is not changed"), 5000);
    } else if (!m_transform.isIdentity()) {
        // Edits are made on the bits as shown: make the bit order / inversion part of the data.
        if (d->editable->canUndo() &&
            QMessageBox::question(this, tr("Edit Bits"),
                                  tr("LSB first / Invert is on. Editing applies it to the data, which clears the undo "
                                     "history of this tab. Continue?")) != QMessageBox::Yes) {
            return false;
        }
        d->editable->applyByteMap(m_source->byteMap());
        setTransform({});
    }
    std::vector<BitEdit> edits = make(*d->editable);
    if (edits.empty()) {
        return false;
    }
    d->editable->apply(label.toStdString(), std::move(edits));
    afterEdit(showAt, showBits, keepSelection);
    statusBar()->showMessage(tr("%1 (Ctrl+Z undoes it)").arg(label), 4000);
    return true;
}

void MainWindow::afterEdit(BitPos showAt, std::uint64_t showBits, bool keepSelection) {
    m_view->setSource(m_source, true);
    if (m_compare->active()) {
        m_compare->setPrimarySource(m_source, m_transform);
    }
    const BitPos size = m_source->bitSize();
    if (size > 0 && !keepSelection) {
        showAt = std::min(showAt, size - 1);
        if (showBits > 1) {
            m_view->selectRange(showAt, std::min(showBits, size - showAt));
        } else {
            m_view->goTo(showAt);
        }
    }
    syncSpinBoxes();
    updateFieldMarks();
    updateInspector();
    updateStatus();
    updateEntropy();
    updatePacketPanel();
    updateTemplatePanel();
    m_view->refreshMarks();
    updateEditActions();
}

void MainWindow::updateEditActions() {
    const EditableSource* e = currentEditable();
    m_act["undo"]->setEnabled(e && e->canUndo());
    m_act["redo"]->setEnabled(e && e->canRedo());
    m_act["undo"]->setText(e && e->canUndo() ? tr("&Undo %1").arg(QString::fromStdString(e->undoLabel())) : tr("&Undo Edit"));
    m_act["redo"]->setText(e && e->canRedo() ? tr("&Redo %1").arg(QString::fromStdString(e->redoLabel())) : tr("&Redo Edit"));
    if (m_current >= 0 && e) {
        const Document& d = *m_docs[static_cast<std::size_t>(m_current)];
        m_docTabs->setTabText(m_current, e->revision() != d.savedRevision ? d.title + QStringLiteral(" •") : d.title);
    }
}

bool MainWindow::confirmDiscardEdits(int index) {
    const Document& d = *m_docs[static_cast<std::size_t>(index)];
    if (!d.editable || d.editable->revision() == d.savedRevision) {
        return true;
    }
    return QMessageBox::question(this, tr("Unsaved Edits"),
                                 tr("%1 has edits that were not saved (File > Save Data As). Close it anyway?").arg(d.title),
                                 QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Discard;
}

namespace {
QString nBits(std::uint64_t n) {
    return n == 1 ? MainWindow::tr("1 bit") : MainWindow::tr("%L1 bits").arg(n);
}

std::uint64_t totalBits(const std::vector<DiffRun>& ranges) {
    std::uint64_t n = 0;
    for (const DiffRun& r : ranges) n += r.length;
    return n;
}
} // namespace

void MainWindow::editInvert() {
    const auto ranges = selectedRanges();
    if (ranges.empty()) return;
    applyEdit(tr("Invert %1").arg(nBits(totalBits(ranges))),
              [ranges](const BitSource& src) { return invertEdits(src, ranges); }, ranges.front().start,
              ranges.size() == 1 ? ranges.front().length : 0, true);
}

void MainWindow::editSet(bool bit) {
    const auto ranges = selectedRanges();
    if (ranges.empty()) return;
    applyEdit(bit ? tr("Set %1 to 1").arg(nBits(totalBits(ranges)))
                  : tr("Set %1 to 0").arg(nBits(totalBits(ranges))),
              [ranges, bit](const BitSource&) { return fillEdits(ranges, bit); }, ranges.front().start,
              ranges.size() == 1 ? ranges.front().length : 0, true);
}

void MainWindow::editDelete() {
    const auto ranges = selectedRanges();
    if (ranges.empty() || !m_source) return;
    if (totalBits(ranges) >= m_source->bitSize()) {
        statusBar()->showMessage(tr("Deleting everything would leave no data"), 4000);
        return;
    }
    applyEdit(tr("Delete %1").arg(nBits(totalBits(ranges))),
              [ranges](const BitSource&) { return deleteEdits(ranges); }, ranges.front().start, 0);
}

void MainWindow::editWrite(bool insert) {
    if (!m_source || m_source->bitSize() == 0) return;
    const auto ranges = selectedRanges();
    const BitPos at = ranges.empty() ? m_view->cursor() : ranges.front().start;
    const bool hasSelection = m_view->selectionEnd() - m_view->selectionStart() > m_view->viewUnitBits() || ranges.size() > 1;

    QDialog dialog(this);
    dialog.setWindowTitle(insert ? tr("Insert Bits") : tr("Write Bits"));
    auto* text = new QLineEdit(&dialog);
    text->setObjectName("bits");
    text->setPlaceholderText(tr("e.g. 1010 0111, or 0x1ACFFC1D"));
    auto* base = new QComboBox(&dialog);
    base->setObjectName("base");
    base->addItems({tr("Binary"), tr("Hex")});
    auto* mode = new QComboBox(&dialog);
    mode->setObjectName("mode");
    mode->addItem(tr("Insert at bit %L1").arg(shownIndex(at)));
    mode->addItem(tr("Overwrite from bit %L1").arg(shownIndex(at)));
    mode->addItem(tr("Fill the selection (repeat the bits)"));
    mode->addItem(tr("Replace the selection (its length may change)"));
    mode->setCurrentIndex(insert ? 0 : (hasSelection ? 2 : 1));
    auto* info = new QLabel(&dialog);
    info->setWordWrap(true);
    auto* form = new QFormLayout;
    form->addRow(tr("Bits:"), text);
    form->addRow(tr("Typed as:"), base);
    form->addRow(tr("Where:"), mode);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto* layout = new QVBoxLayout(&dialog);
    layout->addLayout(form);
    layout->addWidget(info);
    layout->addWidget(buttons);
    Bits bits;
    auto check = [&] {
        const QString typed = text->text().trimmed();
        if (typed.startsWith("0x", Qt::CaseInsensitive) && base->currentIndex() != 1) {
            const QSignalBlocker block(base);
            base->setCurrentIndex(1);
        } else if (typed.startsWith("0b", Qt::CaseInsensitive) && base->currentIndex() != 0) {
            const QSignalBlocker block(base);
            base->setCurrentIndex(0);
        }
        const bool ok = parseBits(text->text().toStdString(), bits, base->currentIndex() == 1);
        const bool needsSelection = mode->currentIndex() >= 2;
        info->setText(!ok ? (text->text().trimmed().isEmpty() ? tr("Type binary digits, or hex digits with Hex or a 0x prefix.")
                                                              : tr("Not valid %1 digits").arg(base->currentText().toLower()))
                          : needsSelection && ranges.empty() ? tr("Select some bits first")
                                                             : nBits(bits.size));
        buttons->button(QDialogButtonBox::Ok)->setEnabled(ok && !(needsSelection && ranges.empty()));
    };
    connect(text, &QLineEdit::textChanged, &dialog, check);
    connect(base, &QComboBox::currentIndexChanged, &dialog, check);
    connect(mode, &QComboBox::currentIndexChanged, &dialog, check);
    check();
    if (dialog.exec() != QDialog::Accepted || bits.size == 0) {
        return;
    }
    const QString n = nBits(bits.size);
    switch (mode->currentIndex()) {
    case 0:
        applyEdit(tr("Insert %1").arg(n), [at, bits](const BitSource&) { return std::vector<BitEdit>{{at, 0, bits, {}}}; }, at, bits.size);
        break;
    case 1:
        applyEdit(tr("Write %1").arg(n), [at, bits](const BitSource&) { return std::vector<BitEdit>{{at, bits.size, bits, {}}}; }, at,
                  bits.size);
        break;
    case 2:
        applyEdit(tr("Fill the selection with %1").arg(n),
                  [ranges, bits](const BitSource&) {
                      std::vector<BitEdit> edits;
                      for (const DiffRun& r : ranges) edits.push_back({r.start, r.length, Bits::repeated(bits, r.length), {}});
                      return edits;
                  },
                  ranges.front().start, ranges.size() == 1 ? ranges.front().length : 0);
        break;
    case 3:
        applyEdit(tr("Replace the selection with %1").arg(n),
                  [ranges, bits](const BitSource&) {
                      std::vector<BitEdit> edits; // last first, so the earlier positions stay valid
                      for (auto it = ranges.rbegin(); it != ranges.rend(); ++it) edits.push_back({it->start, it->length, bits, {}});
                      return edits;
                  },
                  ranges.front().start, ranges.size() == 1 ? bits.size : 0);
        break;
    }
}

void MainWindow::editUndo() {
    EditableSource* e = currentEditable();
    if (!e || !e->canUndo()) {
        statusBar()->showMessage(tr("Nothing to undo in this tab"), 3000);
        return;
    }
    if (jobRunning()) {
        statusBar()->showMessage(tr("A task is reading the data; wait for it or cancel it first"), 4000);
        return;
    }
    if (m_entropyThread) m_entropyThread->wait();
    const QString label = QString::fromStdString(e->undoLabel());
    afterEdit(e->undo(), 0);
    statusBar()->showMessage(tr("Undid: %1").arg(label), 3000);
}

void MainWindow::editRedo() {
    EditableSource* e = currentEditable();
    if (!e || !e->canRedo()) {
        statusBar()->showMessage(tr("Nothing to redo in this tab"), 3000);
        return;
    }
    if (jobRunning()) {
        statusBar()->showMessage(tr("A task is reading the data; wait for it or cancel it first"), 4000);
        return;
    }
    if (m_entropyThread) m_entropyThread->wait();
    const QString label = QString::fromStdString(e->redoLabel());
    afterEdit(e->redo(), 0);
    statusBar()->showMessage(tr("Redid: %1").arg(label), 3000);
}

} // namespace bd
