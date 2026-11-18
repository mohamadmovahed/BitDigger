// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/DisplayFormat.h"
#include "core/Offsets.h"

#include <QMainWindow>

#include <map>
#include <memory>

class QAction;
class QActionGroup;
class QCheckBox;
class QComboBox;
class QLabel;
class QMenu;
class QSpinBox;

namespace bd {

class BitSource;
class BitView;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);

    bool openFile(const QString& path);
    BitView* view() const { return m_view; }

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    struct FormatSettings {
        int rowBits;
        int groupBits;
    };

    void createActions();
    void createToolBar();
    void createStatusBar();
    void loadSettings();
    void saveSettings() const;

    void applyFormat(DisplayFormat format);
    void syncSpinBoxes();
    void onRowBitsChanged(int bits);
    void onGroupBitsChanged(int bits);
    void onShiftChanged(int bits);
    void adjustRowBits(int delta);
    void setOffsetStyle(OffsetStyle style);

    void openDialog();
    void closeFile();
    void goToDialog();
    void copySelection();
    void about();
    void updateStatus();
    void addRecentFile(const QString& path);
    void updateRecentMenu();

    BitView* m_view = nullptr;
    std::shared_ptr<const BitSource> m_source;
    QString m_filePath;

    std::map<DisplayFormat, FormatSettings> m_formatSettings;
    QStringList m_recentFiles;

    QComboBox* m_formatCombo = nullptr;
    QSpinBox* m_rowSpin = nullptr;
    QSpinBox* m_groupSpin = nullptr;
    QSpinBox* m_shiftSpin = nullptr;
    QLabel* m_rowUnitsLabel = nullptr;
    QSpinBox* m_pixelBitsSpin = nullptr;
    QSpinBox* m_pixelSizeSpin = nullptr;
    QCheckBox* m_oneWhiteCheck = nullptr;
    QAction* m_groupTool = nullptr;      // toolbar entries shown only for text formats
    QList<QAction*> m_imageTools;        // toolbar entries shown only for the Image format
    QActionGroup* m_formatActions = nullptr;
    QActionGroup* m_offsetActions = nullptr;
    QMenu* m_recentMenu = nullptr;

    QLabel* m_statusCursor = nullptr;
    QLabel* m_statusSelection = nullptr;
    QLabel* m_statusValue = nullptr;
    QLabel* m_statusSize = nullptr;
};

} // namespace bd
