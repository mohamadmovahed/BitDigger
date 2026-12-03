qt_add_library(bitdigger_gui STATIC
    BitView.h BitView.cpp
    MainWindow.h MainWindow.cpp MainWindowEdit.cpp MainWindowDvb.cpp MainWindowAutocorr.cpp MainWindowInsert.cpp MainWindowLengths.cpp MainWindowAgent.cpp MainWindowFrameFinder.cpp MainWindowSignatures.cpp MainWindowAgentTools.cpp ToolPromotion.h ToolPromotion.cpp
    MathInput.h MathInput.cpp
    AgentPanel.h AgentPanel.cpp
    ChatPanel.h ChatPanel.cpp
    ReportDialog.h ReportDialog.cpp
    NotesPanel.h NotesPanel.cpp
    GotoDialog.h GotoDialog.cpp
    InspectorPanel.h InspectorPanel.cpp
    BookmarkPanel.h BookmarkPanel.cpp
    ProjectFile.h ProjectFile.cpp
    ResultSet.h ResultSet.cpp
    ResultsPanel.h ResultsPanel.cpp
    SearchDialogs.h SearchDialogs.cpp
    FieldPanel.h FieldPanel.cpp
    ToolRegistry.h ToolRegistry.cpp
    ToolDialog.h ToolDialog.cpp
    ConsolePanel.h ConsolePanel.cpp
    Theme.h Theme.cpp
    SelectRangeDialog.h SelectRangeDialog.cpp
    ColumnStatsDialog.h ColumnStatsDialog.cpp
    PacketPanel.h PacketPanel.cpp
    EntropyPanel.h EntropyPanel.cpp
    Recipe.h Recipe.cpp
    TemplatePanel.h TemplatePanel.cpp
    SelectionPanel.h SelectionPanel.cpp
    IndexBase.h IndexBase.cpp
    Report.h Report.cpp
    ComparePane.h ComparePane.cpp
    VoicePanel.h VoicePanel.cpp
    AnalysisWidgets.h AnalysisWidgets.cpp
    TsAnalyzerWindow.h TsAnalyzerWindow.cpp
    AutocorrelationWindow.h AutocorrelationWindow.cpp
    BbFrameWindow.h BbFrameWindow.cpp
)
target_include_directories(bitdigger_gui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bitdigger_gui PUBLIC bitdigger_core bitdigger_tools bitdigger_python bitdigger_agent Qt6::Widgets)
target_compile_definitions(bitdigger_gui PRIVATE BITDIGGER_VERSION="${PROJECT_VERSION}")

# Audio playback in the Voice Player (optional: without Qt Multimedia it can still save WAV files).
find_package(Qt6 QUIET COMPONENTS Multimedia)
if(Qt6Multimedia_FOUND)
    target_link_libraries(bitdigger_gui PUBLIC Qt6::Multimedia)
    target_compile_definitions(bitdigger_gui PRIVATE BITDIGGER_WITH_AUDIO)
    message(STATUS "Voice Player: audio output with Qt Multimedia")
else()
    message(WARNING "Qt Multimedia not found: the Voice Player can save WAV files but not play them")
endif()
