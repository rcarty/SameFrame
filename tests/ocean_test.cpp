#include "ocean.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <vector>

#include "backend.h"
#include "gpu_sort/sort_harness.h"
#include "headless.h"
#include "image/compare.h"
#include "ocean_waves.h"
#include "shader_params.h"
#include "test_adapter.h"

namespace sf = sameframe;

namespace {

using Complex = std::complex<double>;

constexpr int kSkipped = 77;
constexpr uint32_t kWidth = 320;
constexpr uint32_t kHeight = 180;
constexpr size_t kTexels = size_t{kOceanSize} * kOceanSize;
constexpr double kTau = 6.28318530717958648;
// far enough in that a phase kept as a float would be well off
constexpr uint64_t kLateFrame = 1000003;

void onLog(sf::LogLevel level, const char* message, void* user) {
    std::fprintf(stderr, "%s\n", message);
    if (level == sf::LogLevel::Error) ++*static_cast<int*>(user);
}

bool compile(sf::Device& device, sf::ShaderCompiler& compiler, const Demo& demo,
             std::vector<sf::ShaderProgram>* programs, std::vector<std::vector<uint8_t>>* params) {
    ShaderParams values;
    values.set("windSpeed", "13");
    values.set("fetch", "250");
    values.set("swellHeight", "1.6");
    for (const char* name : demo.shaders()) {
        std::string messages;
        if (!compiler.compile(device.caps().backend, name, &programs->emplace_back(), &messages)) {
            std::fprintf(stderr, "%s", messages.c_str());
            return false;
        }
        params->push_back(values.pack(programs->back()));
    }
    return true;
}

// the GPU's starting waves, and what it makes of them
bool runWaves(sf::Device& device, sf::ShaderCompiler& compiler, std::vector<float>* spectrum,
              std::vector<float>* fields) {
    std::vector<sf::ShaderProgram> programs;
    std::vector<std::vector<uint8_t>> params;
    if (!compile(device, compiler, Ocean(), &programs, &params)) return false;
    OceanWaves waves;
    sf::Result result = waves.init(device);
    if (result == sf::Result::Ok) {
        result = waves.setShaders(device, {programs.data(), programs.size()});
    }
    if (result == sf::Result::Ok) result = device.beginFrame();
    if (result == sf::Result::Ok) {
        if (sf::CommandList* cmd = device.beginCommands("ocean test")) {
            GpuTimer noTimer;
            waves.record(*cmd, kLateFrame, {params.data(), params.size()}, noTimer);
            sf::CommandList* const lists[] = {cmd};
            result = device.submit(lists);
        } else {
            result = sf::Result::OutOfMemory;
        }
        device.endFrame();
    }
    const auto read = [&](sf::BufferHandle buffer, size_t batches, std::vector<float>* out) {
        std::vector<uint32_t> words;
        if (result != sf::Result::Ok) return;
        result = download(device, buffer, sf::Access::ComputeRead, kTexels * batches * 4, &words);
        out->resize(words.size());
        if (!words.empty()) std::memcpy(out->data(), words.data(), words.size() * 4);
    };
    read(waves.spectrum(), kOceanCascades, spectrum);
    read(waves.fields(), kOceanBatches, fields);
    device.waitIdle();
    waves.shutdown(device);
    return result == sf::Result::Ok;
}

// the plain radix 2 way, along one line
void transform(Complex* values, size_t stride) {
    std::vector<Complex> line(kOceanSize);
    uint32_t reversed = 0;
    for (uint32_t i = 0; i < kOceanSize; ++i) {
        line[reversed] = values[i * stride];
        uint32_t bit = kOceanSize / 2;
        for (; (reversed & bit) != 0; bit /= 2) reversed ^= bit;
        reversed |= bit;
    }
    for (uint32_t half = 1; half < kOceanSize; half *= 2) {
        for (uint32_t part = 0; part < half; ++part) {
            const Complex turn = std::polar(1.0, kTau * part / (2.0 * half));
            for (uint32_t i = part; i < kOceanSize; i += half * 2) {
                const Complex other = line[i + half] * turn;
                line[i + half] = line[i] - other;
                line[i] += other;
            }
        }
    }
    for (uint32_t i = 0; i < kOceanSize; ++i) values[i * stride] = line[i];
}

// the same waves with doubles, in the same order as the GPU's fields
std::vector<Complex> expectedFields(const std::vector<float>& spectrum,
                                    const std::vector<OceanWave>& waves, uint32_t cascade) {
    const Complex i(0.0, 1.0);
    std::vector<Complex> out(kTexels * 4);
    const double step = kTau / double{kOceanLengths[cascade]};
    for (size_t texel = 0; texel < kTexels; ++texel) {
        const size_t index = cascade * kTexels + texel;
        const auto wave = [&](size_t n) {
            const double whole = static_cast<double>(n);
            return step * (n < kOceanSize / 2 ? whole : whole - double{kOceanSize});
        };
        const double x = wave(texel % kOceanSize);
        const double z = wave(texel / kOceanSize);
        const double size = std::max(std::hypot(x, z), 1e-9);
        const uint64_t turns = waves[index].turns * kLateFrame % kOceanTurn;
        const Complex turn = std::polar(1.0, kTau * static_cast<double>(turns) / kOceanTurn);
        const float* start = &spectrum[index * 4];
        const Complex height = Complex(double{start[0]}, double{start[1]}) * std::conj(turn) +
                               Complex(double{start[2]}, double{start[3]}) * turn;
        out[texel] = height * i * (x + i * z) / size;
        out[kTexels + texel] = height * i * (x + i * z);
        out[kTexels * 2 + texel] = -height * (x * x + i * z * z) / size;
        out[kTexels * 3 + texel] = height * (i - x * z / size);
    }
    for (size_t field = 0; field < 4; ++field) {
        Complex* values = &out[field * kTexels];
        for (size_t n = 0; n < kOceanSize; ++n) transform(values + n * kOceanSize, 1);
        for (size_t n = 0; n < kOceanSize; ++n) transform(values + n, kOceanSize);
    }
    return out;
}

bool testWaves(sf::Device& device, sf::ShaderCompiler& compiler,
               const std::vector<OceanWave>& waves) {
    const char* backend = backendName(device.caps().backend);
    std::vector<float> spectrum;
    std::vector<float> fields;
    if (!runWaves(device, compiler, &spectrum, &fields)) {
        std::fprintf(stderr, "%s couldn't make waves\n", backend);
        return false;
    }
    double worst = 0.0;
    double heights = 0.0;
    for (uint32_t cascade = 0; cascade < kOceanCascades; ++cascade) {
        const std::vector<Complex> expected = expectedFields(spectrum, waves, cascade);
        for (size_t field = 0; field < 4; ++field) {
            double sum = 0.0;
            double furthest = 0.0;
            for (size_t texel = 0; texel < kTexels; ++texel) {
                const size_t at =
                    ((size_t{cascade} * 2 + field / 2) * kTexels + texel) * 4 + field % 2 * 2;
                const Complex got(double{fields[at]}, double{fields[at + 1]});
                const Complex want = expected[field * kTexels + texel];
                const double error = std::abs(got - want);
                // a NaN has to count as wrong
                furthest = error <= furthest ? furthest : error;
                sum += std::norm(want);
                if (field == 3) heights += got.imag() * got.imag();
            }
            const double relative = furthest / std::sqrt(sum / double{kTexels});
            worst = relative <= worst ? worst : relative;
        }
    }
    // four standard deviations is what sailors call the wave height
    const double height = 4.0 * std::sqrt(heights / double{kTexels});
    // JONSWAP adds up to 4.49 m for 13 m/s over 250 km, and the swell is 1.6 m
    constexpr double kWaveHeight = 4.77;
    std::printf("%s: %.2g from the CPU at worst, %.2f m waves\n", backend, worst, height);
    const bool ok = worst < 2e-5 && std::abs(height / kWaveHeight - 1.0) < 0.15;
    if (!ok) std::fprintf(stderr, "%s: the waves are wrong\n", backend);
    return ok;
}

bool same(const sf::Image& a, const sf::Image& b, const char* backend, const char* what) {
    sf::CompareOptions options;
    options.allowedOver = size_t{kWidth} * kHeight / 1000;
    const sf::CompareResult result = compareImages(a, b, options);
    std::printf("%s, %s: %u pixels different, %u over the tolerance\n", backend, what,
                static_cast<unsigned>(result.pixelsDifferent),
                static_cast<unsigned>(result.pixelsOver));
    if (!result.passed) std::fprintf(stderr, "%s, %s: not the same\n", backend, what);
    return result.passed;
}

// foam builds up over time, but the picture can't depend on how it got to a frame
bool testPictures(sf::Device& device, sf::ShaderCompiler& compiler, sf::Image* first) {
    const char* backend = backendName(device.caps().backend);
    Ocean demo;
    HeadlessDemo headless;
    DemoFrame frame;
    sf::OrbitController orbit;
    demo.startCamera(orbit, frame.camera);
    ShaderParams params;
    params.set("windSpeed", "20");
    sf::Image straight;
    sf::Image back;
    sf::Result result = headless.init(device, demo, compiler, kWidth, kHeight);
    const auto draw = [&](uint64_t number, sf::Image* out) {
        frame.number = number;
        if (result == sf::Result::Ok) result = headless.drawImage(device, frame, params, out);
    };
    draw(290, &straight);
    draw(287, &back);
    draw(290, &back);
    headless.shutdown(device);
    if (result != sf::Result::Ok) {
        std::fprintf(stderr, "%s couldn't draw\n", backend);
        return false;
    }
    if (first->rgba.empty()) *first = straight;
    const bool ok = same(straight, back, backend, "went back, then played on");
    return same(*first, straight, backend, "against the first API") && ok;
}

}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    int errors = 0;
    int tested = 0;
    bool ok = true;
    sf::Image first;
    sf::ShaderCompiler compiler(argv[1]);
    const std::vector<OceanWave> waves = makeOceanWaves();
    for (const sf::Backend backend : sf::compiledBackends()) {
        const int errorsBefore = errors;
        sf::DeviceDesc desc;
        desc.backend = backend;
        desc.adapterName = testAdapter();
        desc.log = onLog;
        desc.logUser = &errors;
        sf::Result result = sf::Result::NotReady;
        if (sf::Device* device = createDeviceNow(desc, &result)) {
            ok = testWaves(*device, compiler, waves) && ok;
            ok = testPictures(*device, compiler, &first) && ok;
            sf::destroyDevice(device);
            ++tested;
        } else if (result == sf::Result::Unsupported) {
            errors = errorsBefore;
        } else {
            ok = false;
        }
    }
    if (ok && tested == 0) return kSkipped;
    return ok && errors == 0 ? 0 : 1;
}
