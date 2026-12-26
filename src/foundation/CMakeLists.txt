# E06 · 错误值和诊断只依赖标准库，验证见 I9。
nuclearboat_module(error-codes)
nuclearboat_module(diagnostics PUBLIC nuclearboat_foundation_error_codes
    SOURCES diagnostic-file.hpp diagnostic-file.cpp)
