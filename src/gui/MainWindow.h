// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitEdit.h"
#include "core/PacketLengths.h"

#include "core/FrameSort.h"
#include "core/BitSource.h"
#include "core/DisplayFormat.h"
#include "gui/BookmarkPanel.h"
#include "gui/FieldPanel.h"
#include "core/Offsets.h"
#include "agent/AgentTools.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QMainWindow>
#include <QMessageBox>
#include <QSet>
#include <QPointer>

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
class QTabBar;
class QToolBar;
class QTimer;
class QToolButton;
class QLabel;
class QMenu;
class QSpinBox;

class QThread;

namespace bd {

class BitView;
class BookmarkModel;
class BookmarkPanel;
class InspectorPanel;
class PacketPanel;
class FieldPanel;
class ToolRegistry;
namespace agent {
class AgentServer;
}
class ConsolePanel;
class ITool;
class ResultsPanel;
struct ResultSet;
struct JobResult;
class JobControl;
struct Bookmark;

class MainWindow : public QMainWindow, public agent::Workspace {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    bool openFile(const QString& path);
    BitView* view() const { return m_view; }

    // Python tools written by AI agents (MainWindowAgentTools.cpp).
    void manageAgentTools();
    /// Gives the tool this name, menu and description and makes its script permanent (drops the agent_ prefix).
    bool promoteAgentTool(const QString& id, const QString& name, const QString& category, const QString& description,
                          QString* error = nullptr);
    bool promoteAgentToolDialog(const QString& id);
    /// Asks (once per session and tool) whether to keep an agent-written tool that has proved useful.
    void suggestPromotions();
    void syncAgentToolRecords();

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct FormatSettings {
        int groupBits;
    };

    /// A background job: one at a time, shown in the status bar with progress and Cancel.
    struct Task {
        QString label;
        JobControl* control = nullptr;
        std::shared_ptr<void> owner; ///< keeps `control` alive
        std::function<JobResult()> work;
        std::function<void(const JobResult&, double seconds)> done;
        std::shared_ptr<JobResult> result;
        double seconds = 0;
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
    enum class CopyFormat { Displayed, Binary, Hex, CArray, Base64, Offset, ViewImage, NewTab };
    void copyAs(CopyFormat format);
    QMenu* createCopyMenu(QWidget* parent);
    void selectionToNewTab();
    void selectRangeDialog();
    /// The selected bits as one source (for copying rows/columns selections); nullptr when too large.
    std::shared_ptr<const BitSource> selectedBitsSource(std::uint64_t maxBits) const;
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
    bool runTask(std::shared_ptr<Task> task);

    // Fields and frame sorting
    void addFieldFromSelection();
    void addField(std::uint64_t offset, std::uint64_t length, const QString& name = {});
    void columnStatistics();
    void compareWithTab();
    // DVB-S2 (MainWindowDvb.cpp)
    void bbFrameAnalysis();
    void autocorrelationTool(); ///< MainWindowAutocorr.cpp
    void findFrameStructureTool(); ///< MainWindowFrameFinder.cpp
    void recogniseFormat();        ///< MainWindowSignatures.cpp
    void saveFormatSignature();
    void manageFormatSignatures();
    void insertTab();           ///< MainWindowInsert.cpp
    void lengthsFromField();    ///< MainWindowLengths.cpp
    void clearLengths();
    void tsAnalyzer();
    void runTsAnalysis(std::shared_ptr<const BitSource> source, BitPos begin, BitPos end, const QString& title, bool linked);
    // Bit editing (MainWindowEdit.cpp). The first edit of a tab makes an editable copy in a new tab.
    void editInvert();
    void editSet(bool bit);
    void editDelete();
    void editWrite(bool insert);
    void editUndo();
    void editRedo();
    EditableSource* currentEditable() const;
    /// The selected bits as sorted, disjoint ranges (every selection, in file positions).
    std::vector<DiffRun> selectedRanges() const;
    /// Makes the edits on the current tab (on a new editable copy when it is not editable yet) as one undo step.
    bool applyEdit(const QString& label, const std::function<std::vector<BitEdit>(const BitSource&)>& make,
                   BitPos showAt, std::uint64_t showBits, bool keepSelection = false);
    /// Refreshes everything after the data changed; shows [showAt, +showBits) unless the selection is kept.
    void afterEdit(BitPos showAt, std::uint64_t showBits, bool keepSelection = false);
    void updateEditActions();
    /// Asks before closing a tab with edits that were not saved; false to keep it.
    bool confirmDiscardEdits(int index);
    /// Shows another tab next to this one; both scroll together and differing bits are highlighted.
    void compareSideBySide();
    void closeCompare();
    /// Asks for another tab and a number of its bits to skip; false when cancelled.
    bool chooseOtherTab(const QString& title, const QString& okText, const QString& note, int& index, BitPos& skip);
    QString selectionDescription() const;
    void deleteSelectionToNewTab();
    void exportReport();
    void findFloats();
    void filterRows();
    void sortRowsBySelection();
    /// Runs a frame sort; shows the result as the view order, or (newTab) opens the sorted rows as a new tab.
    void runFrameSort(const FrameSortOptions& options, const QString& by, bool newTab);
    void runToolById(const char* id);
    void updateEntropy();
    void updateEntropyRange();
    void updateFieldMarks();
    void updateFieldValues();
    void sortFrames();
    void showFileOrder();
    void showContextMenu(const QPoint& globalPos);

    // Documents: the opened files and tool outputs, one tab each
    struct Document {
        QString title;
        QString filePath; ///< empty for tool output
        QString origin;   ///< how a tool output was made
        std::shared_ptr<const BitSource> base;
        // State kept while the document is not shown
        std::vector<Bookmark> bookmarks;
        std::vector<Field> fields;
        QJsonObject view;
        QJsonArray recipe; ///< tool steps that made this document from an opened file (see Recipe.h)
        std::shared_ptr<EditableSource> editable; ///< the same data as `base` when the tab can be edited
        std::shared_ptr<const PacketLengths> lengths; ///< packet length of each row, when the rows are packets
        std::uint64_t savedRevision = 0;          ///< editable->revision() when last saved
        int agentId = 0;                          ///< the tab's id for AI agents (stable while open)
        QStringList notes;                        ///< analysis notes (saved in the file's project)
    };
    void storeCurrentDocument();
    void activateDocument(int index);
    int addDocument(std::unique_ptr<Document> doc);
    void closeDocument(int index);
    /// Right-click menu of a tab: close it, the others, those to the right / left, or all.
    void showTabMenu(int index, const QPoint& globalPos);
    /// Closes the tabs whose index `close(i)` is true; `keep` is shown afterwards (when it stays open).
    void closeTabs(int keep, const std::function<bool(int)>& close);
    void addDerivedDocument(std::shared_ptr<const BitSource> bits, const QString& title, const QString& origin,
                            const QJsonArray& recipe = {}, std::shared_ptr<const PacketLengths> lengths = nullptr);
    /// The packet lengths of the current tab when they fit the current rows (width and shift), else nullptr.
    const PacketLengths* currentLengths() const;
    /// Sets the packet lengths of the current tab (nullptr clears them) and updates the view.
    void setCurrentLengths(std::shared_ptr<const PacketLengths> lengths);
    void updateLengthDisplay();
    void saveRecipeOfTab();
    void runSavedRecipe(const QString& path);
    void fillRecipesMenu(QMenu* menu);

    // Tools
    void buildToolsMenu();
    void runTool(const ITool* tool);
    void showPlugins();
    void saveDataAs();
    /// The packets of a tab whose rows are packets: raw without padding, or PCAP.
    void savePacketsAs();

    // Python
    void setupPython();
    QStringList scriptFolders() const;
    void reloadPythonTools();
    void runPythonScript();
    void onJobTick();
    void onJobFinished();
    void cancelJob();
    bool jobRunning() const;
    void jumpToResult(int direction);
    void extractRows(const std::shared_ptr<ResultSet>& set, bool ask);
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
    PacketPanel* m_packetPanel = nullptr;
    class SelectionPanel* m_selectionPanel = nullptr;
    QDockWidget* m_selectionDock = nullptr;
    class EntropyPanel* m_entropyPanel = nullptr;
    class TemplatePanel* m_templatePanel = nullptr;
    QDockWidget* m_templateDock = nullptr;
    void updateTemplatePanel();
    QDockWidget* m_entropyDock = nullptr;
    int m_entropyGeneration = 0;
    QDockWidget* m_packetDock = nullptr;
    void updatePacketPanel();
    BookmarkModel* m_bookmarks = nullptr;
    BookmarkPanel* m_bookmarkPanel = nullptr;
    QDockWidget* m_bookmarkDock = nullptr;
    bool m_restoringProject = false;

    ResultsPanel* m_results = nullptr;
    class ComparePane* m_compare = nullptr;
    class VoicePanel* m_voicePanel = nullptr;
    QDockWidget* m_voiceDock = nullptr;
    /// Bits being played by the Voice Player (shown when "Follow in view" is on).
    bool m_playMarkOn = false;
    BitPos m_playBit = 0;
    std::uint64_t m_playBits = 0;
    QThread* m_entropyThread = nullptr; ///< reads the data; edits wait for it
    std::shared_ptr<const std::vector<std::uint64_t>> m_shownLengths; ///< the lengths given to the view
    QDockWidget* m_resultsDock = nullptr;
    std::shared_ptr<Task> m_task;
    std::vector<std::unique_ptr<Document>> m_docs;
    int m_current = -1;
    QTabBar* m_docTabs = nullptr;
    std::unique_ptr<ToolRegistry> m_tools;
    // AI agents (MCP): see MainWindowAgent.cpp
    std::vector<agent::TabSnapshot> tabs() const override;
    std::vector<const ITool*> analysisTools() const override;
    agent::DataPolicy policy() const override;
    std::variant<agent::CallResult, agent::ActionRequest> prepareAction(const QString& name, const QJsonObject& args) override;
    void requestApproval(int callId, const agent::ActionRequest& request, std::function<void(bool, QString)> answer) override;
    void withdrawApproval(int callId) override;
    bool addTabNote(int tabId, const QString& text, const QString& author) override;
    /// Saves the project of a tab that is not shown (its stored bookmarks, fields, view and notes).
    void saveDocumentProject(const Document& d);
    /// Shows the tab with this agent id; false when it is gone.
    bool showAgentTab(int agentId);
    void createAgentPanel();
    /// True while agent tool calls read the tabs' data (edits must wait).
    bool agentReading() const;
    std::unique_ptr<agent::AgentServer> m_agentServer;
    class AgentPanel* m_agentPanel = nullptr;
    QDockWidget* m_agentDock = nullptr;
    class ChatPanel* m_chatPanel = nullptr;
    class NotesPanel* m_notesPanel = nullptr;
    QDockWidget* m_notesDock = nullptr;
    QDockWidget* m_chatDock = nullptr;
    class QLabel* m_agentStatus = nullptr;
    int m_nextAgentId = 1;
    QMenu* m_toolsMenu = nullptr;
    QToolBar* m_mainToolBar = nullptr;
    bool m_consoleOnToolbar = false;
    std::map<QString, QAction*> m_act; ///< main actions by icon name
    ConsolePanel* m_console = nullptr;
    QDockWidget* m_consoleDock = nullptr;
    std::vector<std::string> m_pythonToolIds;
    QPointer<QMessageBox> m_promotionBox;
    QSet<QString> m_promotionAsked; ///< tools asked about in this session
    int m_rowBits = 128; ///< frame width, shared by all formats
    FieldPanel* m_fieldPanel = nullptr;
    QDockWidget* m_fieldDock = nullptr;
    QLabel* m_sortStatus = nullptr;
    QToolButton* m_unsortButton = nullptr;
    std::thread m_jobThread;
    QTimer* m_jobTimer = nullptr;
    QProgressBar* m_jobProgress = nullptr;
    QToolButton* m_jobCancel = nullptr;
    int m_searchCount = 0;
    QActionGroup* m_formatActions = nullptr;
    QActionGroup* m_offsetActions = nullptr;
    QMenu* m_recentMenu = nullptr;

    QLabel* m_statusCursor = nullptr;
    QLabel* m_statusPointer = nullptr;
    QLabel* m_statusSelection = nullptr;
    QLabel* m_statusValue = nullptr;
    QLabel* m_statusSize = nullptr;
};

} // namespace bd
