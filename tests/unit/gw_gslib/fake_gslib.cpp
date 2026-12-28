// Stand-in for a GSLIB executable in the orchestrator tests (schemas
// tests/unit/gw_gslib/schemas/gslib/fake_{argv,stdin}.json). Like GSLIB it
// reads the .par name from argv[1] or from stdin, skips to the "STAR" line,
// prints errors and still exits with code 0.
//
//   mode 0  write a GeoEAS grid (nx*ny*nz values = cell index; cell 0 = -999)
//   mode 1  print an ERROR and exit 0 without output
//   mode 2  write a malformed grid (wrong row count)
//   mode 3  write the grid, exit with code 3
//   mode 5  write the grid to outfile and to extra
//   mode 6  write nothing, no message
//   mode 7  copy the data file and append a column "fake value" = x + y
//   mode 8  print OMP_NUM_THREADS, write the grid, end with an unterminated line
//   mode 9  argv program that still prompts on stdin (reads one line), then mode 0
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {
std::string first_token(const std::string& line) {
    std::istringstream ss(line);
    std::string t;
    ss >> t;
    return t;
}
int fail(const std::string& msg) {
    std::cout << "ERROR: " << msg << std::endl;
    return 0;   // GSLIB style: exit code 0 on errors
}
bool write_grid(const std::string& path, long long n) {
    std::ofstream out(path);
    if (!out) return false;
    out << "FAKE GRID\n1\nvalue\n";
    for (long long i = 0; i < n; ++i) out << (i == 0 ? -999.0 : static_cast<double>(i)) << "\n";
    return static_cast<bool>(out);
}
}  // namespace

int main(int argc, char** argv) {
    const std::string self = argv[0];
    const bool wants_stdin = self.find("stdin") != std::string::npos;
    std::string par;
    if (wants_stdin) {
        if (argc > 1) return fail("this program reads the parameter file name from stdin");
        std::cout << "Which parameter file do you want to use?" << std::endl;
        std::getline(std::cin, par);
    } else {
        if (argc < 2) return fail("this program takes the parameter file name as an argument");
        par = argv[1];
    }
    std::ifstream in(first_token(par));
    if (!in) return fail("cannot open parameter file '" + par + "'");
    std::string line;
    bool started = false;
    std::vector<std::string> lines;
    while (std::getline(in, line)) {
        if (!started) {
            started = line.rfind("STAR", 0) == 0;
            continue;
        }
        lines.push_back(line);
    }
    if (lines.size() < 12) return fail("parameter file too short");
    const int mode = std::atoi(first_token(lines[0]).c_str());
    const std::string outfile = first_token(lines[1]);
    const std::string infile = first_token(lines[2]);
    const int sleep_ms = std::atoi(first_token(lines[3]).c_str());
    long long nx = 0, ny = 0, nz = 0;
    {
        std::istringstream a(lines[4]), b(lines[5]), c(lines[6]);
        a >> nx;
        b >> ny;
        c >> nz;
    }
    const std::string extra = first_token(lines[7]);
    const std::string datafl = first_token(lines[8]);
    int ixl = 0, iyl = 0, ivr = 0;
    {
        std::istringstream a(lines[9]);
        a >> ixl >> iyl >> ivr;
    }
    std::cout << "fake: mode " << mode << " via " << (wants_stdin ? "stdin" : "argv") << std::endl;
    if (infile != "none") {
        std::ifstream f(infile);
        if (!f) return fail("cannot open input file '" + infile + "'");
    }
    for (int t = 0; t < sleep_ms; t += 50) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (t % 500 == 0) std::cout << "working " << t << std::endl;
    }
    const long long n = nx * ny * nz;
    if (mode == 9) {
        std::cout << "press enter" << std::endl;
        std::string ignored;
        std::getline(std::cin, ignored);
        std::cout << "stdin returned" << std::endl;
    }
    switch (mode) {
        case 8: {
            const char* omp = std::getenv("OMP_NUM_THREADS");
            std::cout << "omp=" << (omp ? omp : "unset") << std::endl;
            if (!write_grid(outfile, n)) return fail("cannot write output");
            std::cout << "last line without newline" << std::flush;
            return 0;
        }
        case 9:
        case 0:
            if (!write_grid(outfile, n)) return fail("cannot write output");
            break;
        case 1: return fail("bad parameters (requested)");
        case 2:
            if (!write_grid(outfile, n > 1 ? n - 1 : 0)) return fail("cannot write output");
            break;
        case 3:
            write_grid(outfile, n);
            std::cout << "exiting with code 3" << std::endl;
            return 3;
        case 5:
            write_grid(outfile, n);
            write_grid(extra, n);
            break;
        case 6: break;
        case 7: {
            std::ifstream d(datafl);
            if (!d) return fail("cannot open data file '" + datafl + "'");
            std::string title, nline;
            std::getline(d, title);
            std::getline(d, nline);
            const int nvar = std::atoi(first_token(nline).c_str());
            std::vector<std::string> names(static_cast<std::size_t>(nvar));
            for (auto& s : names) std::getline(d, s);
            std::ofstream out(outfile);
            out << title << "\n" << nvar + 1 << "\n";
            for (const auto& s : names) out << s << "\n";
            out << "fake value\n";
            std::vector<double> rec(static_cast<std::size_t>(nvar));
            while (true) {
                for (auto& v : rec)
                    if (!(d >> v)) goto done;
                for (double v : rec) out << v << " ";
                out << rec[static_cast<std::size_t>(ixl - 1)] + rec[static_cast<std::size_t>(iyl - 1)] << "\n";
            }
        done:
            break;
        }
        default: return fail("unknown mode");
    }
    std::cout << "fake: done" << std::endl;
    return 0;
}
