// test_main.cpp — entry point for the bundled framework.
// When building against real Catch2 (-DLOB_USE_CATCH2=ON), main() comes from
// Catch2::Catch2WithMain and this file compiles to nothing.

#if !defined(LOB_USE_CATCH2)
#include "test_framework.hpp"

int main() { return minitest::run_all(); }
#endif
