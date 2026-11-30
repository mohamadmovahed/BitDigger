// SPDX-License-Identifier: GPL-3.0-or-later
// Autocorrelation of the selection or the whole data (Tools > Framing).
#include "gui/MainWindow.h"
#include "gui/MathInput.h"

#include "core/Autocorrelation.h"
#include "gui/AutocorrelationWindow.h"
#include "gui/BitView.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QSpinBox>
#include <QStatusBar>
#include <QVBoxLayout>

namespace bd {

namespace {
constexpr std::uint64_t kMaxBits = std::uint64_t{1} << 31; // 256 MiB of data
}

void MainWindow::autocorrelationTool() {
    if (!m_source || m_source->bitSize() < 2 || m_current < 0) return;
    if (jobRunning()) {
        statusBar()->showMessage(tr("Another task is running; cancel it first"), 3000);
        return;
    }
    const std::vector<DiffRun> selected = selectedRanges();
    std::uint64_t selectedBits = 0;
    for (const DiffRun& r : selected) selectedBits += r.length;
    const bool hasSelection = m_view->hasUserSelection() && selectedBits > m_view->viewUnitBits();

    QDialog d(this);
    d.setWindowTitle(tr("Autocorrelation"));
    auto* scope = new QComboBox(&d);
    scope->setObjectName("scope");
    scope->addItem(tr("Whole data (%L1 bits)").arg(m_source->bitSize()));
    scope->addItem(tr("Selection (%L1 bits)").arg(selectedBits));
    scope->setCurrentIndex(hasSelection ? 1 : 0);
    scope->setEnabled(hasSelection);
    auto* lag = new ExprSpinBox(&d);
    lag->setObjectName("maxLag");
    lag->setRange(1, 1 << 24);
    lag->setGroupSeparatorShown(true);
    lag->setSuffix(tr(" bits"));
    auto updateLag = [&] {
        const std::uint64_t n = scope->currentIndex() == 1 ? selectedBits : m_source->bitSize();
        lag->setMaximum(static_cast<int>(std::min<std::uint64_t>(n - 1, 1u << 24)));
        lag->setValue(static_cast<int>(std::min<std::uint64_t>(n / 2, 16384)));
    };
    updateLag();
    QObject::connect(scope, &QComboBox::currentIndexChanged, &d, updateLag);
    lag->setToolTip(tr("Lags 0 to this are computed. Small lags are compared directly (64 bits at a time); large ones "
                       "use FFT, whose time grows only slowly with the lag."));
    auto* centre = new QCheckBox(tr("Remove the mean (for data with more ones than zeros, or the reverse)"), &d);
    centre->setObjectName("removeMean");
    centre->setToolTip(tr("Centres the ±1 values on their mean before correlating, so unbalanced data gives a baseline near 0 "
                          "instead of the mean squared. Peaks stay where they are."));
    auto* form = new QFormLayout;
    form->addRow(tr("Data:"), scope);
    form->addRow(tr("Largest lag:"), lag);
    form->addRow(QString(), centre);
    auto* note = new QLabel(tr("Correlates the bits with themselves shifted by every lag. Bits are taken as −1 (0) and +1 (1), "
                               "so balanced random data stays near 0 and a frame period shows as peaks at its multiples. When "
                               "ones and zeros are not equally common, the baseline is the mean squared: Remove the mean "
                               "brings it to 0. With a column selection the selected bits of each row are joined."), &d);
    note->setWordWrap(true);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    auto* layout = new QVBoxLayout(&d);
    layout->addWidget(note);
    layout->addLayout(form);
    layout->addWidget(buttons);
    if (d.exec() != QDialog::Accepted) return;

    const std::vector<DiffRun> ranges = scope->currentIndex() == 1 ? selected : std::vector<DiffRun>{{0, m_source->bitSize()}};
    const auto maxLag = static_cast<std::uint64_t>(lag->value());
    const bool removeMean = centre->isChecked();
    const QString what = scope->currentIndex() == 1 ? tr("selection of %1").arg(m_docs[static_cast<std::size_t>(m_current)]->title)
                                                    : m_docs[static_cast<std::size_t>(m_current)]->title;
    auto values = std::make_shared<std::vector<double>>();
    auto bitCount = std::make_shared<std::uint64_t>(0);
    auto control = std::make_shared<JobControl>();
    auto task = std::make_shared<Task>();
    task->label = tr("Autocorrelation");
    task->control = control.get();
    task->owner = control;
    task->work = [source = m_source, ranges, maxLag, removeMean, control, values, bitCount] {
        const PackedBits bits = packBits(*source, ranges, kMaxBits);
        *bitCount = bits.size;
        *values = autocorrelation(bits, maxLag, *control, 0, removeMean);
        JobResult r;
        r.cancelled = control->cancelled();
        return r;
    };
    task->done = [this, values, bitCount, what, removeMean](const JobResult& r, double seconds) {
        if (r.cancelled || values->empty()) return;
        auto* w = new AutocorrelationWindow(values, *bitCount, what, this, removeMean);
        connect(w, &AutocorrelationWindow::rowWidthRequested, this, [this](std::uint64_t bits) {
            m_rowSpin->setValue(static_cast<int>(std::min<std::uint64_t>(bits, std::uint64_t{1} << 20)));
            statusBar()->showMessage(tr("Rows are %L1 bits wide").arg(bits), 3000);
        });
        w->show();
        const bool fft = chooseAutocorrMethod(*bitCount, values->size() - 1) == AutocorrMethod::Fft;
        w->setWindowTitle(w->windowTitle() + (fft ? tr(" (FFT)") : tr(" (direct)")));
        statusBar()->showMessage(tr("Autocorrelation of %L1 bits, %L2 lags, in %3 s (%4)")
                                     .arg(*bitCount).arg(values->size()).arg(seconds, 0, 'f', 1).arg(fft ? tr("by FFT") : tr("directly")), 5000);
    };
    runTask(task);
}

} // namespace bd
