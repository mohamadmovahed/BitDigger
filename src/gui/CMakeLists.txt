qt_add_library(bitdigger_gui STATIC
    BitView.h BitView.cpp
    MainWindow.h MainWindow.cpp MainWindowEdit.cpp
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
)
target_include_directories(bitdigger_gui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bitdigger_gui PUBLIC bitdigger_core bitdigger_tools bitdigger_python Qt6::Widgets)
target_compile_definitions(bitdigger_gui PRIVATE BITDIGGER_VERSION="${PROJECT_VERSION}")
