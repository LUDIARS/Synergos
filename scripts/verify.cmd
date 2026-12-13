@echo off
rem Revisor verification: build the C++ native contracts, run every ctest, then the Node gates.
rem The Rust workspace is not built here (Rust is being replaced by C++, spec/plan/cpp-migration.md).
rem Usage: scripts\verify.cmd   (builds into build-native\ at the repository root)
setlocal
set "ROOT=%~dp0.."
set "BUILD=%ROOT%\build-native"

cmake -S "%ROOT%" -B "%BUILD%" -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release || exit /b 1
cmake --build "%BUILD%" --config Release --parallel 4 || exit /b 1
ctest --test-dir "%BUILD%" -C Release --timeout 600 --output-on-failure || exit /b 1

cd /d "%ROOT%" || exit /b 1
node --test "scripts/gate/tests/*.test.mjs" "scripts/site/tests/*.test.mjs" || exit /b 1
node scripts/gate/contract-registry.mjs || exit /b 1
node scripts/gate/fuzz-registry.mjs || exit /b 1
node scripts/gate/no-direct-sign.mjs || exit /b 1
