// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/NotesPanel.h"

#include "agent/Knowledge.h"

#include <QDate>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

namespace bd {

namespace {
QListWidget* makeList(QWidget* parent, const char* name) {
    auto* l = new QListWidget(parent);
    l->setObjectName(name);
    l->setWordWrap(true);
    l->setAlternatingRowColors(true);
    l->setSelectionMode(QAbstractItemView::ExtendedSelection);
    l->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    return l;
}
} // namespace

QString NotesPanel::stamp(const QString& author, const QString& text) {
    return QStringLiteral("%1 %2: %3").arg(QDate::currentDate().toString(Qt::ISODate), author, text);
}

NotesPanel::NotesPanel(QWidget* parent) : QWidget(parent) {
    auto* fileBox = new QGroupBox(tr("This file"), this);
    m_file = makeList(fileBox, "fileNotes");
    m_file->setToolTip(tr("Findings, hypotheses ruled out and open questions, kept in the file's project. Double-click to edit."));
    m_fileInput = new QLineEdit(fileBox);
    m_fileInput->setObjectName("fileNoteInput");
    m_fileInput->setPlaceholderText(tr("Add a note and press Enter"));
    auto* fileDelete = new QPushButton(tr("Delete"), fileBox);
    auto* fileRow = new QHBoxLayout;
    fileRow->addWidget(m_fileInput, 1);
    fileRow->addWidget(fileDelete);
    auto* fileLayout = new QVBoxLayout(fileBox);
    fileLayout->addWidget(m_file, 1);
    fileLayout->addLayout(fileRow);

    auto* lessonBox = new QGroupBox(tr("Lessons for all files"), this);
    m_lessons = makeList(lessonBox, "lessons");
    m_lessons->setToolTip(tr("What holds for every analysis, e.g. \"our receivers write captures LSB first\". Agents read these too."));
    m_lessonInput = new QLineEdit(lessonBox);
    m_lessonInput->setObjectName("lessonInput");
    m_lessonInput->setPlaceholderText(tr("Add a lesson and press Enter"));
    auto* lessonDelete = new QPushButton(tr("Delete"), lessonBox);
    auto* lessonRow = new QHBoxLayout;
    lessonRow->addWidget(m_lessonInput, 1);
    lessonRow->addWidget(lessonDelete);
    auto* lessonLayout = new QVBoxLayout(lessonBox);
    lessonLayout->addWidget(m_lessons, 1);
    lessonLayout->addLayout(lessonRow);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->addWidget(fileBox, 3);
    layout->addWidget(lessonBox, 2);

    auto emitFile = [this] {
        if (!m_loading) emit fileNotesChanged(fileNotes());
    };
    connect(m_fileInput, &QLineEdit::returnPressed, this, [this, emitFile] {
        const QString t = m_fileInput->text().trimmed();
        if (t.isEmpty() || !m_fileInput->isEnabled()) return;
        auto* item = new QListWidgetItem(stamp(tr("you"), t), m_file);
        item->setFlags(item->flags() | Qt::ItemIsEditable);
        m_fileInput->clear();
        emitFile();
    });
    connect(fileDelete, &QPushButton::clicked, this, [this, emitFile] {
        qDeleteAll(m_file->selectedItems());
        emitFile();
    });
    connect(m_file, &QListWidget::itemChanged, this, [emitFile] { emitFile(); });
    connect(m_lessonInput, &QLineEdit::returnPressed, this, [this] {
        const QString t = m_lessonInput->text().trimmed();
        if (t.isEmpty()) return;
        agent::addLesson(t, tr("you"));
        m_lessonInput->clear();
        refreshLessons();
    });
    connect(lessonDelete, &QPushButton::clicked, this, [this] {
        qDeleteAll(m_lessons->selectedItems());
        saveLessons();
    });
    connect(m_lessons, &QListWidget::itemChanged, this, [this] {
        if (!m_loading) saveLessons();
    });
    refreshLessons();
}

void NotesPanel::setFileNotes(const QStringList& notes, bool hasFile) {
    m_loading = true;
    m_file->clear();
    for (const QString& n : notes) {
        auto* item = new QListWidgetItem(n, m_file);
        item->setFlags(item->flags() | Qt::ItemIsEditable);
    }
    m_fileInput->setEnabled(hasFile);
    m_fileInput->setPlaceholderText(hasFile ? tr("Add a note and press Enter") : tr("Open a file to keep notes with it"));
    m_loading = false;
}

QStringList NotesPanel::fileNotes() const {
    QStringList out;
    for (int i = 0; i < m_file->count(); ++i) out << m_file->item(i)->text();
    return out;
}

void NotesPanel::refreshLessons() {
    m_loading = true;
    m_lessons->clear();
    for (const auto& l : agent::loadLessons()) {
        auto* item = new QListWidgetItem(l.text, m_lessons);
        item->setData(Qt::UserRole, l.id);
        item->setToolTip(tr("%1, %2").arg(l.author, l.created.left(10)));
        item->setFlags(item->flags() | Qt::ItemIsEditable);
    }
    m_loading = false;
}

void NotesPanel::saveLessons() {
    // Keep authors and dates of the lessons still listed; take their (edited) text from the list.
    const auto old = agent::loadLessons();
    std::vector<agent::Lesson> kept;
    for (int i = 0; i < m_lessons->count(); ++i) {
        const QString id = m_lessons->item(i)->data(Qt::UserRole).toString();
        const auto it = std::find_if(old.begin(), old.end(), [&](const agent::Lesson& l) { return l.id == id; });
        agent::Lesson l = it != old.end() ? *it : agent::Lesson{id, {}, tr("you"), QDate::currentDate().toString(Qt::ISODate)};
        l.text = m_lessons->item(i)->text();
        kept.push_back(l);
    }
    agent::saveLessons(kept);
}

} // namespace bd
