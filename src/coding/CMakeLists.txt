# Coding algorithms: LFSR scramblers, Berlekamp-Massey, convolutional codes and Viterbi decoding.
add_library(bitdigger_coding STATIC
    Lfsr.h Lfsr.cpp
    Convolutional.h Convolutional.cpp
    Gf2.h Gf2.cpp
    Crc.h Crc.cpp
    ReedSolomon.h ReedSolomon.cpp
    Bch.h Bch.cpp
)
target_include_directories(bitdigger_coding PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_compile_features(bitdigger_coding PUBLIC cxx_std_20)
