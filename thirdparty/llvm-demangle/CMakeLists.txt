add_library (llvm_demangle STATIC
    lib/Demangle/ItaniumDemangle.cpp
)
target_compile_features (llvm_demangle PUBLIC cxx_std_17)
target_include_directories (llvm_demangle PUBLIC include)

install (
    FILES LICENSE.TXT
    DESTINATION doc
    RENAME LICENSE-llvm.txt
)
