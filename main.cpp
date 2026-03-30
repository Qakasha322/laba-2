#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

struct Matrix {
    int n = 0;
    std::vector<double> data;

    Matrix() = default;

    explicit Matrix(int size)
        : n(size), data(static_cast<size_t>(size) * static_cast<size_t>(size), 0.0) {}

    double& at(int row, int col) {
        return data[static_cast<size_t>(row) * static_cast<size_t>(n) + static_cast<size_t>(col)];
    }

    const double& at(int row, int col) const {
        return data[static_cast<size_t>(row) * static_cast<size_t>(n) + static_cast<size_t>(col)];
    }
};

struct RunInfo {
    std::string mode;
    std::string caseName;
    int n = 0;
    int threads = 1;
    int coreLimit = 1;
    int logicalProcessors = 1;
    long long operations = 0;
    double ms = 0.0;
    double mflops = 0.0;
    double speedup = 0.0;
    double efficiency = 0.0;
    std::string verifyStatus;
};

static constexpr double kTolerance = 1e-9;

static bool fileExists(const std::string& path) {
    std::ifstream f(path.c_str());
    return f.good();
}

#ifdef _WIN32
static void ensureDirectory(const char* path) {
    CreateDirectoryA(path, nullptr);
}
#else
static void ensureDirectory(const char* path) {
    (void)path;
}
#endif

static void ensureProjectDirs() {
    ensureDirectory("results");
    ensureDirectory("scripts");
}

static bool readMatrix(const std::string& path, Matrix& matrix) {
    std::ifstream in(path.c_str());
    if (!in) {
        std::cerr << "Error: cannot open file " << path << "\n";
        return false;
    }

    int n = 0;
    if (!(in >> n) || n <= 0) {
        std::cerr << "Error: invalid matrix size in " << path << "\n";
        return false;
    }

    matrix = Matrix(n);
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
            if (!(in >> matrix.at(i, j))) {
                std::cerr << "Error: invalid matrix data in " << path << "\n";
                return false;
            }
        }
    }

    return true;
}

static bool writeMatrix(const std::string& path, const Matrix& matrix) {
    std::ofstream out(path.c_str());
    if (!out) {
        std::cerr << "Error: cannot write to file " << path << "\n";
        return false;
    }

    out << matrix.n << "\n";
    out << std::setprecision(15);

    for (int i = 0; i < matrix.n; ++i) {
        for (int j = 0; j < matrix.n; ++j) {
            out << matrix.at(i, j);
            if (j + 1 < matrix.n) {
                out << ' ';
            }
        }
        out << "\n";
    }

    return true;
}

static Matrix transpose(const Matrix& matrix) {
    Matrix result(matrix.n);
    for (int i = 0; i < matrix.n; ++i) {
        for (int j = 0; j < matrix.n; ++j) {
            result.at(j, i) = matrix.at(i, j);
        }
    }
    return result;
}

static Matrix generateMatrix(int n, uint32_t seed) {
    Matrix matrix(n);
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> dist(-10.0, 10.0);

    for (double& value : matrix.data) {
        value = dist(rng);
    }

    return matrix;
}

static bool matricesAlmostEqual(const Matrix& lhs, const Matrix& rhs, double tolerance = kTolerance) {
    if (lhs.n != rhs.n) {
        return false;
    }

    for (size_t i = 0; i < lhs.data.size(); ++i) {
        if (std::fabs(lhs.data[i] - rhs.data[i]) > tolerance) {
            return false;
        }
    }

    return true;
}

static int runPythonCommand(const std::string& scriptAndArgs) {
    const std::string cmdPython = "python " + scriptAndArgs;
    int code = std::system(cmdPython.c_str());
    if (code == 0) {
        return 0;
    }

    if (code == 9009) {
        const std::string cmdPyLauncher = "py -3 " + scriptAndArgs;
        return std::system(cmdPyLauncher.c_str());
    }

    return code;
}

static bool isPythonInterpreterAvailable() {
    const int pythonCode = std::system("python --version >nul 2>nul");
    if (pythonCode == 0) {
        return true;
    }

    const int pyLauncherCode = std::system("py -3 --version >nul 2>nul");
    return pyLauncherCode == 0;
}

static int getLogicalProcessorCount() {
    const unsigned int count = std::thread::hardware_concurrency();
    return count == 0 ? 1 : static_cast<int>(count);
}

static std::vector<int> buildPowerOfTwoSeries(int maxValue) {
    std::vector<int> values;
    for (int current = 1; current <= maxValue; current *= 2) {
        values.push_back(current);
        if (current > maxValue / 2) {
            break;
        }
    }

    if (values.empty()) {
        values.push_back(1);
    }

    if (values.back() != maxValue && (maxValue & (maxValue - 1)) == 0) {
        values.back() = maxValue;
    }

    return values;
}

struct AffinityScope {
#ifdef _WIN32
    HANDLE processHandle = GetCurrentProcess();
    DWORD_PTR originalProcessMask = 0;
    DWORD_PTR originalSystemMask = 0;
    bool changed = false;
#endif

    ~AffinityScope() {
#ifdef _WIN32
        if (changed) {
            SetProcessAffinityMask(processHandle, originalProcessMask);
        }
#endif
    }
};

static bool applyCoreLimit(int requestedCores, int& actualCores, AffinityScope& scope) {
#ifdef _WIN32
    DWORD_PTR processMask = 0;
    DWORD_PTR systemMask = 0;
    if (!GetProcessAffinityMask(scope.processHandle, &processMask, &systemMask)) {
        actualCores = getLogicalProcessorCount();
        return false;
    }

    std::vector<DWORD_PTR> availableBits;
    for (int bit = 0; bit < static_cast<int>(sizeof(DWORD_PTR) * 8); ++bit) {
        DWORD_PTR mask = (static_cast<DWORD_PTR>(1) << bit);
        if ((processMask & mask) != 0) {
            availableBits.push_back(mask);
        }
    }

    if (availableBits.empty()) {
        actualCores = getLogicalProcessorCount();
        return false;
    }

    actualCores = std::max(1, std::min(requestedCores, static_cast<int>(availableBits.size())));

    DWORD_PTR limitedMask = 0;
    for (int i = 0; i < actualCores; ++i) {
        limitedMask |= availableBits[static_cast<size_t>(i)];
    }

    scope.originalProcessMask = processMask;
    scope.originalSystemMask = systemMask;

    if (limitedMask != processMask && SetProcessAffinityMask(scope.processHandle, limitedMask)) {
        scope.changed = true;
    }

    return true;
#else
    actualCores = std::max(1, requestedCores);
    (void)scope;
    return false;
#endif
}

static Matrix multiplyOpenMP(const Matrix& a, const Matrix& bTranspose, int requestedThreads) {
    const int n = a.n;
    Matrix result(n);
    const int threadCount = std::max(1, requestedThreads);

#ifdef _OPENMP
#pragma omp parallel for schedule(static) num_threads(threadCount)
#endif
    for (int i = 0; i < n; ++i) {
        const double* rowA = &a.data[static_cast<size_t>(i) * static_cast<size_t>(n)];
        for (int j = 0; j < n; ++j) {
            const double* rowBT = &bTranspose.data[static_cast<size_t>(j) * static_cast<size_t>(n)];
            double sum = 0.0;
            for (int k = 0; k < n; ++k) {
                sum += rowA[k] * rowBT[k];
            }
            result.at(i, j) = sum;
        }
    }

    return result;
}

static double calculateMflops(long long operations, double ms) {
    if (ms <= std::numeric_limits<double>::epsilon()) {
        return 0.0;
    }
    return static_cast<double>(operations) / (ms * 1000.0);
}

static bool runManualCase(const std::string& fileA,
                          const std::string& fileB,
                          const std::string& fileC,
                          int requestedThreads,
                          int requestedCoreLimit,
                          RunInfo& info) {
    Matrix a;
    Matrix b;

    if (!readMatrix(fileA, a) || !readMatrix(fileB, b)) {
        return false;
    }

    if (a.n != b.n) {
        std::cerr << "Error: matrix sizes must match\n";
        return false;
    }

    const Matrix bTranspose = transpose(b);
    const long long operations = 2LL * a.n * a.n * a.n;

    AffinityScope affinityScope;
    int actualCoreLimit = requestedCoreLimit;
    applyCoreLimit(requestedCoreLimit, actualCoreLimit, affinityScope);

    const int actualThreads = std::max(1, std::min(requestedThreads, actualCoreLimit));

    const auto t1 = std::chrono::high_resolution_clock::now();
    Matrix c = multiplyOpenMP(a, bTranspose, actualThreads);
    const auto t2 = std::chrono::high_resolution_clock::now();

    if (!writeMatrix(fileC, c)) {
        return false;
    }

    const double ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
    const double mflops = calculateMflops(operations, ms);

    std::string verifyStatus = "SKIPPED";
    if (isPythonInterpreterAvailable()) {
        const std::string verifyArgs =
            "scripts/verify.py \"" + fileA + "\" \"" + fileB + "\" \"" + fileC + "\"";
        const int verifyCode = runPythonCommand(verifyArgs);

        verifyStatus = "FAILED";
        if (verifyCode == 0) {
            verifyStatus = "OK";
        } else if (verifyCode == 9009) {
            verifyStatus = "SKIPPED";
        }
    }

    info.mode = "manual";
    info.caseName = "manual";
    info.n = a.n;
    info.threads = actualThreads;
    info.coreLimit = actualCoreLimit;
    info.logicalProcessors = getLogicalProcessorCount();
    info.operations = operations;
    info.ms = ms;
    info.mflops = mflops;
    info.speedup = 1.0;
    info.efficiency = 1.0;
    info.verifyStatus = verifyStatus;

    std::cout << "Manual multiplication finished\n";
    std::cout << "Matrix size: " << a.n << "x" << a.n << "\n";
    std::cout << "Threads: " << actualThreads << "\n";
    std::cout << "Active logical processors: " << actualCoreLimit << "\n";
    std::cout << "Time: " << std::fixed << std::setprecision(3) << ms << " ms\n";
    std::cout << "Performance: " << std::fixed << std::setprecision(3) << mflops << " MFLOPS\n";
    std::cout << "Verification: " << verifyStatus << "\n";
    std::cout << "Result file: " << fileC << "\n";

    return true;
}

static void writeCsvHeader(const std::string& csvPath) {
    std::ofstream out(csvPath.c_str(), std::ios::trunc);
    out << "mode,case,n,threads,core_limit,logical_processors,operations,time_ms,mflops,speedup,efficiency,verify\n";
}

static void appendCsv(const std::string& csvPath, const RunInfo& info) {
    std::ofstream out(csvPath.c_str(), std::ios::app);
    out << info.mode << ","
        << info.caseName << ","
        << info.n << ","
        << info.threads << ","
        << info.coreLimit << ","
        << info.logicalProcessors << ","
        << info.operations << ","
        << std::fixed << std::setprecision(3) << info.ms << ","
        << std::fixed << std::setprecision(3) << info.mflops << ","
        << std::fixed << std::setprecision(3) << info.speedup << ","
        << std::fixed << std::setprecision(3) << info.efficiency << ","
        << info.verifyStatus << "\n";
}

static std::vector<RunInfo> runBenchmarkSeries() {
    const std::vector<int> sizes = {200, 400, 800, 1200, 1600, 2000};
    const int logicalProcessors = getLogicalProcessorCount();
    const std::vector<int> coreLimits = buildPowerOfTwoSeries(logicalProcessors);

    std::vector<RunInfo> results;

    std::cout << "Logical processors available: " << logicalProcessors << "\n";
    std::cout << "Benchmark sizes:";
    for (int size : sizes) {
        std::cout << ' ' << size;
    }
    std::cout << "\n";

    for (int size : sizes) {
        std::cout << "\n=== Matrix size " << size << "x" << size << " ===\n";

        Matrix a = generateMatrix(size, 1000u + static_cast<uint32_t>(size));
        Matrix b = generateMatrix(size, 2000u + static_cast<uint32_t>(size));
        Matrix bTranspose = transpose(b);
        const long long operations = 2LL * size * size * size;

        Matrix reference = multiplyOpenMP(a, bTranspose, 1);

        for (int coreLimit : coreLimits) {
            const std::vector<int> threadCounts = buildPowerOfTwoSeries(coreLimit);
            double baselineMs = 0.0;

            for (int threadCount : threadCounts) {
                AffinityScope affinityScope;
                int actualCoreLimit = coreLimit;
                applyCoreLimit(coreLimit, actualCoreLimit, affinityScope);

                const int actualThreads = std::max(1, std::min(threadCount, actualCoreLimit));

                const auto t1 = std::chrono::high_resolution_clock::now();
                Matrix result = multiplyOpenMP(a, bTranspose, actualThreads);
                const auto t2 = std::chrono::high_resolution_clock::now();

                const double ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
                const double mflops = calculateMflops(operations, ms);
                const bool ok = matricesAlmostEqual(result, reference);

                if (actualThreads == 1 || baselineMs <= 0.0) {
                    baselineMs = ms;
                }

                RunInfo info;
                info.mode = "benchmark";
                info.caseName = "n" + std::to_string(size) + "_c" + std::to_string(actualCoreLimit) + "_t" +
                                std::to_string(actualThreads);
                info.n = size;
                info.threads = actualThreads;
                info.coreLimit = actualCoreLimit;
                info.logicalProcessors = logicalProcessors;
                info.operations = operations;
                info.ms = ms;
                info.mflops = mflops;
                info.speedup = baselineMs > 0.0 ? baselineMs / ms : 0.0;
                info.efficiency = actualThreads > 0 ? info.speedup / static_cast<double>(actualThreads) : 0.0;
                info.verifyStatus = ok ? "OK" : "FAILED";
                results.push_back(info);

                std::cout << "cores=" << std::setw(2) << actualCoreLimit
                          << " threads=" << std::setw(2) << actualThreads
                          << " time=" << std::setw(10) << std::fixed << std::setprecision(3) << ms << " ms"
                          << " speedup=" << std::setw(7) << std::fixed << std::setprecision(3) << info.speedup
                          << " verify=" << info.verifyStatus << "\n";
            }
        }
    }

    return results;
}

static void printUsage() {
    std::cout << "Usage:\n";
    std::cout << "  matrix_mul_omp --benchmark\n";
    std::cout << "  matrix_mul_omp A.txt B.txt C.txt [threads] [core_limit]\n\n";
    std::cout << "If no arguments are passed, benchmark mode is used.\n";
}

int main(int argc, char* argv[]) {
    ensureProjectDirs();
    const std::string csvPath = "results/timing.csv";
    writeCsvHeader(csvPath);
    const bool pythonAvailable = isPythonInterpreterAvailable();

    if (argc == 1 || (argc == 2 && std::string(argv[1]) == "--benchmark")) {
        const std::vector<RunInfo> results = runBenchmarkSeries();
        for (const RunInfo& info : results) {
            appendCsv(csvPath, info);
        }

        if (pythonAvailable) {
            const std::string visualizeArgs = "scripts/visualize.py \"" + csvPath + "\"";
            runPythonCommand(visualizeArgs);
        }

        std::cout << "\nBenchmark completed. CSV: " << csvPath << "\n";
        return 0;
    }

    if (argc >= 4 && argc <= 6) {
        const int logicalProcessors = getLogicalProcessorCount();
        const int requestedThreads = argc >= 5 ? std::max(1, std::atoi(argv[4])) : logicalProcessors;
        const int requestedCoreLimit = argc >= 6 ? std::max(1, std::atoi(argv[5])) : logicalProcessors;

        RunInfo info;
        if (!runManualCase(argv[1], argv[2], argv[3], requestedThreads, requestedCoreLimit, info)) {
            return 1;
        }

        appendCsv(csvPath, info);
        if (pythonAvailable) {
            const std::string visualizeArgs = "scripts/visualize.py \"" + csvPath + "\"";
            runPythonCommand(visualizeArgs);
        }
        return info.verifyStatus == "FAILED" ? 1 : 0;
    }

    printUsage();
    return 1;
}
