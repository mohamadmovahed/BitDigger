// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QStringList>
#include <QWidget>

class QLineEdit;
class QListWidget;

namespace bd {

/// View > Notes: analysis notes kept with the file (findings, dead ends, open questions) and lessons that apply to
/// all files. People and AI agents both write them; agents read them before they start (get_notes).
class NotesPanel : public QWidget {
    Q_OBJECT
public:
    explicit NotesPanel(QWidget* parent = nullptr);
    void setFileNotes(const QStringList& notes, bool hasFile);
    QStringList fileNotes() const;
    /// Re-reads the lessons (an agent may have added one).
    void refreshLessons();
    /// "2026-12-03 you: text"
    static QString stamp(const QString& author, const QString& text);

signals:
    void fileNotesChanged(const QStringList& notes);

private:
    void saveLessons();

    QListWidget* m_file;
    QLineEdit* m_fileInput;
    QListWidget* m_lessons;
    QLineEdit* m_lessonInput;
    bool m_loading = false;
};

} // namespace bd
