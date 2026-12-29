#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <string>

#include "backend.h"
#include "timing.h"

namespace sf = sameframe;

namespace {

constexpr double kLeft = 64.0;
constexpr double kRight = 936.0;
constexpr double kTop = 120.0;
constexpr double kBottom = 420.0;

std::string format(const char* text, ...) {
    char buffer[512];
    va_list args;
    va_start(args, text);
    std::vsnprintf(buffer, sizeof(buffer), text, args);
    va_end(args);
    return buffer;
}

std::string escape(const std::string& text) {
    std::string out;
    for (const char c : text) {
        if (c == '&') {
            out += "&amp;";
        } else if (c == '<') {
            out += "&lt;";
        } else {
            out += c;
        }
    }
    return out;
}

std::string text(double x, double y, const char* style, const std::string& content) {
    return format("<text x=\"%.1f\" y=\"%.1f\" class=\"%s\">", x, y, style) + escape(content) +
           "</text>\n";
}

std::string styles(const TimingReport& report) {
    std::string light;
    std::string dark;
    for (const BackendTimes& times : report.backends) {
        const char* name = backendName(times.backend);
        light += format(" .%s{stroke:#%06x}", name, backendColor(times.backend, false));
        dark += format(" .%s{stroke:#%06x}", name, backendColor(times.backend, true));
    }
    return "<style>text{font:13px system-ui,sans-serif;fill:#666}"
           " .title{font-size:18px;font-weight:600;fill:#191919} .value{fill:#191919}"
           " .end{text-anchor:end} .middle{text-anchor:middle} .back{fill:#fff}"
           " .grid{stroke:#e4e4e4} .line{fill:none;stroke-width:2;stroke-linejoin:round}"
           " .key{stroke-width:3;stroke-linecap:round}" +
           light +
           " @media(prefers-color-scheme:dark){text{fill:#9c9c9c} .title,.value{fill:#efefef}"
           " .back{fill:#191919} .grid{stroke:#333}" +
           dark + "}</style>\n";
}

std::string axes(const TimingReport& report, size_t frames, double top) {
    std::string out;
    constexpr int kSteps = 4;
    for (int i = 0; i <= kSteps; ++i) {
        const double part = static_cast<double>(i) / kSteps;
        const double y = kBottom - (kBottom - kTop) * part;
        out += format("<path class=\"grid\" d=\"M%.1f %.1fH%.1f\"/>\n", kLeft, y, kRight);
        out += text(kLeft - 8.0, y + 4.0, "end", format("%.4g", top * part));
        const double x = kLeft + (kRight - kLeft) * part;
        const uint64_t frame =
            report.firstFrame + static_cast<uint64_t>(static_cast<double>(frames - 1) * part);
        out += text(x, kBottom + 20.0, "middle", std::to_string(frame));
    }
    out += text(kLeft, kTop - 12.0, "", "ms");
    out += text((kLeft + kRight) * 0.5, kBottom + 40.0, "middle", "frame");
    return out;
}

std::string line(const std::vector<double>& values, double top, const char* name) {
    std::string out = format("<path class=\"line %s\" d=\"", name);
    const double last = std::max(static_cast<double>(values.size()) - 1.0, 1.0);
    for (size_t i = 0; i < values.size(); ++i) {
        const double x = kLeft + (kRight - kLeft) * static_cast<double>(i) / last;
        const double y = kBottom - (kBottom - kTop) * values[i] / top;
        out += format("%c%.1f %.1f", i == 0 ? 'M' : 'L', x, y);
    }
    return out + "\"/>\n";
}

std::string table(const TimingReport& report, double y) {
    std::string out = text(kLeft, y, "", "median ms per frame");
    const double column = 150.0;
    double x = 420.0;
    for (const BackendTimes& times : report.backends) {
        out += format("<path class=\"key %s\" d=\"M%.1f %.1fh14\"/>\n", backendName(times.backend),
                      x - 90.0, y - 4.0);
        out += text(x, y, "end value", backendName(times.backend));
        x += column;
    }
    for (const std::string& name : timeNames(report)) {
        y += 22.0;
        out += text(kLeft, y, "value", name);
        x = 420.0;
        for (const BackendTimes& times : report.backends) {
            out += text(x, y, "end value", format("%.3f", median(frameTimes(times, name))));
            x += column;
        }
    }
    return out;
}

bool save(const std::string& path, const std::string& content) {
    std::ofstream file(path, std::ios::binary);
    file << content;
    file.close();
    if (file) return true;
    std::fprintf(stderr, "can't write %s\n", path.c_str());
    return false;
}

}

void printTimes(const TimingReport& report) {
    std::printf("%s at %u x %u, median ms per frame\n%-20s", report.demo.c_str(), report.width,
                report.height, "");
    for (const BackendTimes& times : report.backends) {
        std::printf("%10s", backendName(times.backend));
    }
    std::printf("\n");
    for (const std::string& name : timeNames(report)) {
        std::printf("%-20s", name.c_str());
        for (const BackendTimes& times : report.backends) {
            std::printf("%10.3f", median(frameTimes(times, name)));
        }
        std::printf("\n");
    }
}

bool saveCsv(const std::string& path, const TimingReport& report) {
    std::string out = "demo,width,height,backend,adapter,round,frame,name,ms\n";
    for (const BackendTimes& times : report.backends) {
        const std::string start = report.demo + format(",%u,%u,", report.width, report.height) +
                                  backendName(times.backend) + ",\"" + times.adapter + "\",";
        for (size_t round = 0; round < times.rounds.size(); ++round) {
            uint64_t number = report.firstFrame;
            for (const TimedFrame& frame : times.rounds[round]) {
                const std::string row =
                    start + std::to_string(round + 1) + "," + std::to_string(number++) + ",";
                out += row + format("CPU,%.6f\n", frame.cpu);
                if (frame.passes.empty()) continue;
                out += row + format("GPU,%.6f\n", totalTime(frame.passes));
                for (const PassTime& pass : frame.passes) {
                    out += row + "\"" + pass.name + format("\",%.6f\n", pass.milliseconds);
                }
            }
        }
    }
    return save(path, out);
}

bool saveGraph(const std::string& path, const TimingReport& report) {
    const std::vector<std::string> names = timeNames(report);
    const std::string shown = names.size() > 1 ? "GPU" : "CPU";
    double highest = 0.0;
    size_t frames = 1;
    for (const BackendTimes& times : report.backends) {
        for (const double value : frameTimes(times, shown)) highest = std::max(highest, value);
        if (!times.rounds.empty()) frames = std::max(frames, times.rounds[0].size());
    }
    const double top = axisTop(highest);
    const double height = kBottom + 110.0 + 22.0 * static_cast<double>(names.size());

    std::string out =
        format("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 1000 %.0f\">\n", height);
    out += styles(report);
    out += "<rect class=\"back\" width=\"100%\" height=\"100%\"/>\n";
    out += text(kLeft, 36.0, "title", shown + " time per frame: " + report.demo);
    std::string detail =
        format("%u x %u, one backend at a time, median of %u rounds", report.width, report.height,
               static_cast<unsigned>(report.backends[0].rounds.size()));
#if !defined(NDEBUG)
    detail += ", debug build so slower than it should be";
#endif
    out += text(kLeft, 58.0, "", detail);
    out += text(kLeft, 78.0, "", report.backends[0].adapter);
    out += axes(report, frames, top);
    for (const BackendTimes& times : report.backends) {
        out += line(frameTimes(times, shown), top, backendName(times.backend));
    }
    out += table(report, kBottom + 76.0);
    return save(path, out + "</svg>\n");
}
