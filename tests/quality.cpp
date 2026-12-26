// SPDX-License-Identifier: LicenseRef-hdslave-Plug-in-1.0
//
// How clean the sound is, in numbers. Each part feeds the engine something whose right answer is known and prints what
// comes out beside it, with a limit for each number that matters.  spirals-quality [PART...]
#include "dsp/engine.h"
#include "dsp/laws.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace spirals;

namespace
{
constexpr double kPi = 3.14159265358979323846, kRate = 44100.0;
using Wave = std::vector<double>;
using Bins = std::vector<std::complex<double>>;

void fft(Bins& a)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
            std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        std::vector<std::complex<double>> w(len / 2);
        for (size_t k = 0; k < len / 2; ++k)
            w[k] = std::polar(1.0, -2.0 * kPi * static_cast<double>(k) / static_cast<double>(len));
        for (size_t i = 0; i < n; i += len)
            for (size_t k = 0; k < len / 2; ++k)
            {
                const auto u = a[i + k], v = a[i + k + len / 2] * w[k];
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
            }
    }
}

int gFailed = 0;
double under(double value, double limit)
{
    if (! (value < limit))
    {
        ++gFailed;
        std::printf("FAILED: %.2f is over the limit of %.2f in the line that ends here:\n", value, limit);
    }
    return value;
}

constexpr int kSize = 65536;
double db(double power) { return 10.0 * std::log10(std::max(power, 1e-30)); }

// The power in each bin, so that a sine of amplitude 1 has a sum of 1 around its bin.
struct Spectrum
{
    std::vector<double> power;
    explicit Spectrum(const float* x)
    {
        // Kaiser, 200 dB: nothing leaks past 14 bins.
        const double beta = 21.0;
        auto bessel = [](double v) {
            double s = 1.0, t = 1.0;
            for (int i = 1; i < 80; ++i)
                t *= (v / (2.0 * i)) * (v / (2.0 * i)), s += t;
            return s;
        };
        static const std::vector<double> window = [&] {
            std::vector<double> w(kSize);
            for (int i = 0; i < kSize; ++i)
            {
                const double r = 2.0 * i / (kSize - 1) - 1.0;
                w[static_cast<size_t>(i)] = bessel(beta * std::sqrt(1.0 - r * r)) / bessel(beta);
            }
            return w;
        }();
        double sum = 0.0;
        Bins a(kSize);
        for (size_t i = 0; i < kSize; ++i)
        {
            a[i] = x[i] * window[i];
            sum += window[i] * window[i];
        }
        fft(a);
        power.resize(kSize / 2 + 1);
        for (size_t i = 0; i < power.size(); ++i)
            power[i] = 4.0 * std::norm(a[i]) / (sum * kSize);
    }
    double around(double hertz, double width = 0.0) const // the power within so many hertz of it
    {
        const double bin = std::fabs(hertz) * kSize / kRate, reach = 14.0 + width * kSize / kRate;
        double p = 0.0;
        for (int i = std::max(0, static_cast<int>(bin - reach)); i <= std::min(kSize / 2, static_cast<int>(bin + reach)); ++i)
            p += power[static_cast<size_t>(i)];
        return p;
    }
    double all(double from = 0.0, double to = 22050.0) const
    {
        double p = 0.0;
        for (int i = static_cast<int>(from * kSize / kRate); i <= static_cast<int>(to * kSize / kRate) && i <= kSize / 2; ++i)
            p += power[static_cast<size_t>(i)];
        return p;
    }
};

struct Rig
{
    std::unique_ptr<Engine> engine = std::make_unique<Engine>();
    Rig()
    {
        engine->init(kRate);
        Controls& c = engine->controls;
        c.mix = 1.0f;
        c.delaySync = false;
        c.delay = static_cast<float>(delayKnob(0.02));
    }
    Controls& set() { return engine->controls; }
    // The left output after `skip` frames.
    std::vector<float> run(const std::function<double(int)>& in, int skip, int frames = kSize)
    {
        std::vector<float> out;
        float l[64], r[64];
        for (int n = 0; n < skip + frames; n += 64)
        {
            for (int i = 0; i < 64; ++i)
                l[i] = r[i] = static_cast<float>(in(n + i));
            Song song;
            song.beat = n * song.perFrame;
            engine->process(l, r, l, r, 64, song);
            out.insert(out.end(), l, l + 64);
        }
        return {out.begin() + skip, out.begin() + skip + frames};
    }
};
std::function<double(int)> sine(double hertz, double level = 0.5)
{
    return [=](int n) { return level * std::sin(2.0 * kPi * std::fmod(hertz * n / kRate, 1.0)); };
}

void shifter()
{
    std::printf("shifter: a sine, shifted up by 100 Hz. The other sideband and everything else that comes out, in dB below it.\n");
    std::printf("    hertz   level   other    rest\n");
    for (const double f : {25.0, 30.0, 40.0, 60.0, 120.0, 250.0, 1000.0, 3000.0, 8000.0, 12000.0, 16000.0, 19000.0, 21000.0})
    {
        Rig rig;
        rig.set().shift = static_cast<float>(shiftKnob(100.0, false));
        const Spectrum s(rig.run(sine(f), 44100).data());
        const double want = s.around(f + 100.0), other = s.around(f - 100.0);
        std::printf("  %7.0f %7.2f %7.1f %7.1f\n", f, under(std::fabs(db(want * 4.0)), 0.05) * (want < 0.25 ? -1.0 : 1.0),
                    // The lows are let through early rather than kept clean: down there the ear is no judge of a sideband.
                    under(db(other / want), f >= 250.0 ? -79.0 : f >= 120.0 ? -75.0 : f >= 60.0 ? -56.0 : f >= 40.0 ? -49.0 : f >= 30.0 ? -38.0 : -28.0),
                    under(db((s.all() - want - other) / want), -115.0));
    }
}

void sweep()
{
    std::printf("sweep: a 1 kHz sine while the LFO moves SHIFT. What is left far from where the sine goes, in dB below it.\n");
    struct Case { const char* name; int range; double shift, amount, rate; int shape; };
    for (const Case& c : {Case{"Fine, 5 Hz sine", kFine, 0.4, 0.5, 5.0, kSine}, Case{"Wide, 0.5 Hz sine", kWide, 0.2, 0.2, 0.5, kSine},
                          Case{"Wide, 5 Hz sine", kWide, 0.2, 0.2, 5.0, kSine}, Case{"Wide, 5 Hz saw", kWide, 0.2, 0.2, 5.0, kSaw},
                          Case{"Wide, 30 Hz sine", kWide, 0.2, 0.2, 30.0, kSine}, Case{"Note, 5 Hz sine", kNote, 0.0, 0.2, 5.0, kSine}})
    {
        Rig rig;
        rig.set().range = c.range;
        rig.set().shift = static_cast<float>(c.shift);
        rig.set().amount = static_cast<float>(c.amount);
        rig.set().rate = static_cast<float>(rateKnob(c.rate));
        rig.set().shape = c.shape;
        const Spectrum s(rig.run(sine(1000.0), 44100).data());
        std::printf("  %-18s 4-7 kHz %7.1f   7-12 kHz %7.1f   12-20 kHz %7.1f\n", c.name, under(db(s.all(4000, 7000) / s.all()), -90.0), db(s.all(7000, 12000) / s.all()),
                    db(s.all(12000, 20000) / s.all()));
    }
    for (const int target : {kToPhase, kToLowPass})
        for (const double rate : {1.0, 10.0, 60.0})
        {
            Rig rig;
            rig.set().target = target;
            rig.set().amount = 0.5f;
            rig.set().lowPass = static_cast<float>(lowPassKnob(1500.0));
            rig.set().rate = static_cast<float>(rateKnob(rate));
            const Spectrum s(rig.run(sine(1000.0), 44100).data());
            std::printf("  %-9s %2.0f Hz sine  4-7 kHz %7.1f   7-12 kHz %7.1f   12-20 kHz %7.1f\n", target == kToPhase ? "Phase," : "Low-Pass,", rate,
                        under(db(s.all(4000, 7000) / s.all()), rate > 10.0 ? -72.0 : -100.0), db(s.all(7000, 12000) / s.all()), db(s.all(12000, 20000) / s.all()));
        }
}

void reading()
{
    std::printf("reading: a sine through a delay that sways (chorus). What does not belong to it, in dB below it, and its level.\n");
    std::printf("    hertz   level    rest\n");
    for (const double f : {200.0, 1000.0, 5000.0, 8000.0, 12000.0, 15000.0, 18000.0})
    {
        Rig rig;
        rig.set().target = kToDelay;
        rig.set().amount = 0.05f;
        rig.set().rate = static_cast<float>(rateKnob(1.0));
        const Spectrum s(rig.run(sine(f), 44100).data());
        const double want = s.around(f, f * 0.02 + 20.0);
        std::printf("  %7.0f %7.2f %7.1f\n", f, -under(-db(want * 4.0), 0.35), under(db((s.all() - want) / want), -85.0));
    }
    std::printf("reading: short still delays between two frames: the level of a sine, in dB\n    millis ");
    for (const double f : {1000.0, 5000.0, 10000.0, 15000.0, 18000.0})
        std::printf(" %7.0f", f);
    for (const double ms : {0.0345, 0.06, 0.1, 0.17, 0.193, 0.51, 3.0055})
    {
        std::printf("\n  %8.4f ", ms);
        for (const double f : {1000.0, 5000.0, 10000.0, 15000.0, 18000.0})
        {
            Rig rig;
            rig.set().delay = static_cast<float>(delayKnob(ms * 0.001));
            const Spectrum s(rig.run(sine(f), 44100).data());
            std::printf(" %7.2f", db(s.around(f) * 4.0));
        }
    }
    std::printf("\n");
}

void bend()
{
    std::printf("bend: the delay time runs down, so everything plays an octave higher. A sine whose octave is past half the sample rate\n"
                "      has nowhere to go: what is left of it folds back, in dB below the input. The first two rows can and should be heard.\n");
    for (const double f : {3000.0, 9000.0, 12000.0, 13000.0, 14000.0, 16000.0, 18000.0, 20000.0})
    {
        Rig rig;
        rig.set().delay = 1.0f; // a second
        int at = 0;
        const auto in = [&](int n) {
            if (n >= 88200)
                rig.set().delay = static_cast<float>(delayKnob(0.02));
            at = n;
            return 0.5 * std::sin(2.0 * kPi * std::fmod(f * n / kRate, 1.0));
        };
        std::vector<float> x = rig.run(in, 88200 + 4096, 32768);
        double sum = 0.0;
        for (const float v : x)
            sum += static_cast<double>(v) * v;
        std::printf("  %6.0f Hz -> %6.0f: %7.1f\n", f, 2 * f > 22050 ? 44100 - 2 * f : 2 * f, under(db(sum / 32768.0 * 8.0), f >= 13000.0 ? -35.0 : f >= 12000.0 ? -17.0 : 0.1));
    }
}

void loop()
{
    std::printf("loop: one click after 1, 10 and 40 repeats at full feedback: level in dB and lateness in frames against 1 kHz\n    hertz");
    const int each = 8192;
    std::vector<float> x;
    {
        Rig rig;
        rig.set().delay = static_cast<float>(delayKnob(each / kRate));
        rig.set().feedback = 1.0f;
        rig.set().mix = 1.0f;
        x = rig.run([](int n) { return n == 0 ? 0.25 : 0.0; }, 0, each * 43);
    }
    const double tones[] = {30, 50, 80, 150, 400, 1000, 4000, 10000, 15000, 18000, 20000};
    for (const double f : tones)
        std::printf(" %7.0f", f);
    for (const int repeat : {1, 10, 40})
    {
        Bins a(static_cast<size_t>(each));
        for (int i = 0; i < each; ++i)
            a[static_cast<size_t>(i)] = x[static_cast<size_t>(each * repeat - 1024 + i)] * 4.0;
        fft(a);
        const auto late = [&](double f) {
            const auto k = static_cast<size_t>(f * each / kRate + 0.5);
            const double turn = std::arg(a[k + 1] / a[k]);
            return -turn * each / (2.0 * kPi);
        };
        std::printf("\n  %2d   dB", repeat);
        for (const double f : tones)
        {
            const double level = db(std::norm(a[static_cast<size_t>(f * each / kRate + 0.5)]));
            std::printf(" %7.2f", repeat > 10 ? level : under(level, 0.05));
        }
        std::printf("\n     late");
        for (const double f : tones)
        {
            double d = late(f) - late(1000.0);
            std::printf(" %7.1f", repeat > 1 ? d : under(d, 380.0));
        }
        std::printf("   (1 kHz: %.1f)", late(1000.0) - 1024.0);
    }
    std::printf("\n");
}

void drive()
{
    std::printf("drive: a loud sine goes once through the feedback at 100 %%. Its true harmonics, and the tones that are not harmonics, in dB\n"
                "       below it.\n");
    for (const double f : {437.0, 1739.0, 3907.0, 7841.0})
        for (const double level : {1.2, 2.0, 4.0})
        {
            Rig rig;
            rig.set().feedback = 1.0f;
            rig.set().delaySync = true; // 1/2 at 60 bpm: 2 seconds
            rig.set().delay = 1.0f;
            float l[64], r[64];
            std::vector<float> out;
            for (int n = 0; n < 88200 * 3; n += 64)
            {
                for (int i = 0; i < 64; ++i)
                    l[i] = r[i] = n + i < 88200 ? static_cast<float>(level * std::sin(2.0 * kPi * std::fmod(f * (n + i) / kRate, 1.0))) : 0.0f;
                Song song;
                song.perFrame = 1.0 / kRate;
                song.beat = n * song.perFrame;
                rig.engine->process(l, r, l, r, 64, song);
                out.insert(out.end(), l, l + 64);
            }
            const Spectrum s(out.data() + 88200 * 2 + 10000);
            double harmonic = 0.0;
            for (int h = 2; h * f < 22050.0; ++h)
                harmonic += s.around(h * f);
            const double base = s.around(f);
            std::printf("  %6.0f Hz at %.1f: level %6.2f   harmonics %7.1f   others %7.1f\n", f, level, db(base * 4.0) - 6.02, db(harmonic / base),
                        under(db((s.all(30) - harmonic - base) / base), level < 1.5 ? -60.0 : level < 3.0 ? -35.0 : -15.0));
        }
}

void mirror()
{
    std::printf("mirror: Anti Refl on. A sine pushed through 0 Hz or past half the sample rate, in dB below the input.\n");
    struct Case { double f, shift; };
    for (const Case& c : {Case{60, -80}, Case{60, -150}, Case{150, -190}, Case{500, -900}, Case{3000, -4000}, Case{15000, 8000}, Case{19000, 5000}, Case{21000, 1500}})
    {
        Rig rig;
        rig.set().range = std::fabs(c.shift) > 199.0 ? kWide : kFine;
        rig.set().shift = static_cast<float>(shiftKnob(c.shift, std::fabs(c.shift) > 199.0));
        rig.set().antiReflect = true;
        const Spectrum s(rig.run(sine(c.f), 44100).data());
        std::printf("  %6.0f Hz by %6.0f: %7.1f\n", c.f, c.shift, under(db(s.all() * 4.0), c.f + c.shift > -30.0 && c.f + c.shift < 0.0 ? -22.0 : std::fabs(c.shift) < 200.0 ? -48.0 : -80.0));
    }
}

void quiet()
{
    std::printf("quiet: a sine far below full scale. Noise and other tones, in dB below full scale.\n");
    for (const double level : {-20.0, -60.0, -90.0})
        for (const double f : {50.0, 1000.0})
        {
            Rig rig;
            rig.set().feedback = 0.7f;
            rig.set().smear = 0.5f;
            rig.set().highPass = 0.2f;
            const Spectrum s(rig.run(sine(f, std::pow(10.0, level / 20.0)), 88200).data());
            std::printf("  %4.0f dB, %5.0f Hz: %7.1f\n", level, f, under(db(s.all() - s.around(f)), -130.0));
        }
}
} // namespace

int main(int argc, char** argv)
{
    const struct { const char* name; void (*run)(); } parts[] = {{"shifter", shifter}, {"sweep", sweep}, {"reading", reading}, {"bend", bend},
                                                                 {"loop", loop}, {"drive", drive}, {"mirror", mirror}, {"quiet", quiet}};
    for (const auto& p : parts)
    {
        bool wanted = argc < 2;
        for (int i = 1; i < argc; ++i)
            wanted |= std::string(argv[i]) == p.name;
        if (wanted)
            p.run();
    }
    std::printf("%d numbers over their limits\n", gFailed);
    return gFailed ? 1 : 0;
}
