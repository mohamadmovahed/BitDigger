# Core library: pure C++20, no Qt dependency, so it can also back a command-line tool.
add_library(bitdigger_core STATIC
    BitSource.h BitSource.cpp
    FileSource.h FileSource.cpp
    DisplayFormat.h DisplayFormat.cpp
    RowLayout.h RowLayout.cpp
    ScrollMapper.h ScrollMapper.cpp
    Offsets.h Offsets.cpp
    Bcd.h Bcd.cpp
    Inspector.h Inspector.cpp
    ResultStore.h ResultStore.cpp
    Job.h Job.cpp
    Search.h StringFinder.cpp PatternSearch.cpp FloatSearch.cpp
    Field.h Field.cpp
    TempArray.h TempArray.cpp
    FrameSort.h FrameSort.cpp
    BitWriter.h BitWriter.cpp
    Export.h Export.cpp
    ExtractRows.h ExtractRows.cpp
    Selection.h Selection.cpp
    ColumnStats.h ColumnStats.cpp
    PacketDecode.h PacketDecode.cpp
    Analysis.h Analysis.cpp
    Compare.h Compare.cpp
    BitEdit.h BitEdit.cpp
    Audio.h Audio.cpp
    DvbS2.h DvbS2.cpp
    TsAnalysis.h TsAnalysis.cpp
    Autocorrelation.h Autocorrelation.cpp
    PacketLengths.h PacketLengths.cpp
    Expression.h Expression.cpp
    FrameFinder.h FrameFinder.cpp
    Randomness.h Randomness.cpp
    Compressed.h Compressed.cpp
    Timestamps.h Timestamps.cpp
    Geo.h Geo.cpp
    Positions.h Positions.cpp
    Signatures.h Signatures.cpp
    Template.h Template.cpp
)
target_include_directories(bitdigger_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_features(bitdigger_core PUBLIC cxx_std_20)

find_package(Threads REQUIRED)
target_link_libraries(bitdigger_core PUBLIC Threads::Threads)
