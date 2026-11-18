// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitSource.h"
#include "core/DisplayFormat.h"
#include "core/Offsets.h"

#include <QJsonObject>
#include <QMainWindow>

#include <functional>
#include <map>
#include <thread>
#include <memory>

class QAction;
class QActionGroup;
class QCheckBox;
class QComboBox;
class QDockWidget;
class QLineEdit;
class QProgressBar;
class QTimer;
class QToolButton;
class QLabel;
class QMenu;
class QSpinBox;

namespace bd {

class BitView;
class BookmarkModel;
class BookmarkPanel;
class InspectorPanel;
class ResultsPanel;
struct ResultSet;
struct JobResult;
class JobControl;
struct Bookmark;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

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
    void createDocks();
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

    void setTransform(BitTransform transform);
    void applyBcdFromWidgets();
    void syncBcdWidgets();
    void updateInspector();
    void addBookmark();
    void jumpToBookmark(int direction);
    void showBookmark(const Bookmark& bookmark);
    void updateMarks();
    void saveProject();
    void loadProject();
    QJsonObject viewState() const;
    void applyViewState(const QJsonObject& state);

    // Searches (one background job at a time)
    void findStrings();
    void findPattern();
    void startJob(std::shared_ptr<ResultSet> set, std::function<JobResult(JobControl&)> run);
    void onJobTick();
    void onJobFinished();
    void cancelJob();
    bool jobRunning() const;
    void jumpToResult(int direction);
    void updateStatus();
    void addRecentFile(const QString& path);
    void updateRecentMenu();

    BitView* m_view = nullptr;
    std::shared_ptr<const BitSource> m_baseSource; ///< the file as stored
    std::shared_ptr<const BitSource> m_source;     ///< with bit order / inversion applied
    BitTransform m_transform;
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
    QList<QAction*> m_bcdTools;          // toolbar entries shown only for the BCD format
    QComboBox* m_bcdCodeCombo = nullptr;
    QCheckBox* m_bcdSwapCheck = nullptr;
    QCheckBox* m_bcdFillerCheck = nullptr;
    QCheckBox* m_bcdSignCheck = nullptr;
    QLineEdit* m_bcdCustomEdit = nullptr;
    QAction* m_bcdCustomTool = nullptr;
    QAction* m_lsbFirstAction = nullptr;
    QAction* m_invertAction = nullptr;

    InspectorPanel* m_inspector = nullptr;
    QDockWidget* m_inspectorDock = nullptr;
    BookmarkModel* m_bookmarks = nullptr;
    BookmarkPanel* m_bookmarkPanel = nullptr;
    QDockWidget* m_bookmarkDock = nullptr;
    bool m_restoringProject = false;

    ResultsPanel* m_results = nullptr;
    QDockWidget* m_resultsDock = nullptr;
    std::shared_ptr<ResultSet> m_job;
    std::thread m_jobThread;
    QTimer* m_jobTimer = nullptr;
    QProgressBar* m_jobProgress = nullptr;
    QToolButton* m_jobCancel = nullptr;
    int m_searchCount = 0;
    QActionGroup* m_formatActions = nullptr;
    QActionGroup* m_offsetActions = nullptr;
    QMenu* m_recentMenu = nullptr;

    QLabel* m_statusCursor = nullptr;
    QLabel* m_statusSelection = nullptr;
    QLabel* m_statusValue = nullptr;
    QLabel* m_statusSize = nullptr;
};

} // namespace bd
