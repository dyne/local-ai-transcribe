#include "media_decode.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

template<class Function>
void rejects(Function function) {
    bool rejected = false;
    try { function(); } catch (const std::exception&) { rejected = true; }
    require(rejected, "invalid input accepted");
}

void check_boundaries() {
    // At 1 kHz these samples also identify their position in milliseconds.
    std::vector<float> audio(30009, .5F);
    std::fill(audio.begin() + 27000, audio.begin() + 27400, 0.F);
    // A later soft pause is also 10 dB down. Prefer it over the digital silence.
    std::fill(audio.begin() + 28400, audio.begin() + 28800, .02F);
    audio.back() = -.75F;
    for (const int packet : {137, 40000}) {
        for (const bool gap : {false, true}) {
            std::size_t pos = 0;
            bool extra = gap;
            transcribe::MediaReader reader([&](transcribe::AudioFrame& frame) {
                if (pos == audio.size()) {
                    if (!extra) return false;
                    extra = false;
                    frame = {{.8F}, 1000, 100.};
                    return true;
                }
                const auto end = std::min(audio.size(), pos + packet);
                frame.audio.assign(audio.begin() + pos, audio.begin() + end);
                frame.time_seconds = 2. + pos / 1000.;
                frame.sample_rate = 1000;
                pos = end;
                return true;
            }, {});
            transcribe::MediaChunk first, tail;
            require(reader.next(first) && reader.next(tail), "expected two contiguous windows");
            const auto cut = first.audio.size();
            require(cut >= 28400 && cut <= 28800, "boundary inside the later qualifying pause");
            require(first.start_seconds == 2. && std::abs(tail.start_seconds - (2. + cut / 1000.)) < 1e-10,
                    "source timestamps at pause");
            require(tail.audio.size() == audio.size() - cut &&
                    std::equal(first.audio.begin(), first.audio.end(), audio.begin()) &&
                    std::equal(tail.audio.begin(), tail.audio.end(), audio.begin() + cut),
                    "all source samples appear exactly once");
            if (gap) require(reader.next(tail) && tail.start_seconds == 100. && tail.audio.size() == 1,
                             "isolated fragment after timestamp gap");
            require(!reader.next(tail), "unexpected extra window");
        }
    }
}

void check_continuous_sound() {
    // At 100 Hz with a two-second cap, look ahead by half a second.
    for (const int samples : {1, 200, 201, 400, 401}) {
        int step = 0;
        transcribe::MediaReader reader([&](transcribe::AudioFrame& frame) {
            if (++step == 1) frame = {std::vector<float>(samples, .4F), 100, 0.};
            else if (step == 2) frame = {{.1F}, 8000, samples / 100.};
            else return false;
            return true;
        }, {}, 2.);
        int seen = 0;
        transcribe::MediaChunk chunk;
        while (seen < samples) {
            require(reader.next(chunk) && chunk.sample_rate == 100, "flush old rate first");
            const auto remaining = samples - seen;
            const auto expected = remaining <= 200 ? remaining : std::min(200, remaining - 50);
            require(chunk.audio.size() == static_cast<std::size_t>(expected) &&
                    std::abs(chunk.start_seconds - seen / 100.) < 1e-10,
                    "prefer full windows and rebalance a short final tail");
            seen += expected;
        }
        require(reader.next(chunk) && chunk.sample_rate == 8000 && chunk.audio.size() == 1 &&
                chunk.start_seconds == samples / 100., "flush isolated new rate at EOF");
        require(!reader.next(chunk), "unexpected extra audio after rate change");
    }
}

void contracts() {
    check_boundaries();
    check_continuous_sound();
    using transcribe::MediaTiming;
    using transcribe::media_duration_seconds;
    require(media_duration_seconds(MediaTiming{1, 2, 10, 50}) == 11, "audio end and origin");
    require(media_duration_seconds(MediaTiming{1, {}, 10, 50}) == 10, "unknown audio start");
    require(media_duration_seconds(MediaTiming{0, {}, {}, 12.5}) == 12.5, "container duration fallback");
    require(!media_duration_seconds(MediaTiming{}), "unknown duration");
    const auto infinity = std::numeric_limits<double>::infinity();
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    for (const double invalid : {-1.0, 0.0, infinity, nan}) {
        require(!media_duration_seconds(MediaTiming{0, {}, invalid, 50}), "invalid audio duration fallback");
        require(!media_duration_seconds(MediaTiming{0, {}, {}, invalid}), "invalid container duration");
    }
    for (const double invalid : {-1.0, 0.0, 30.00001, infinity, -infinity, nan}) {
        rejects([&] { transcribe::MediaReader reader([](auto&) { return false; }, {}, invalid); });
    }
    rejects([] { transcribe::MediaReader reader(transcribe::MediaReader::FrameSource{}, {}); });
    for (const int invalid_rate : {0, -1}) {
        rejects([&] {
            transcribe::MediaReader reader([&](auto& frame) {
                frame = transcribe::AudioFrame{{0}, invalid_rate, {}}; return true;
            }, {});
            transcribe::MediaChunk chunk; reader.next(chunk);
        });
    }
    for (const double invalid : {infinity, -infinity, nan}) {
        rejects([&] {
            transcribe::MediaReader reader([&](auto& frame) {
                frame = transcribe::AudioFrame{{0}, 16000, invalid}; return true;
            }, {});
            transcribe::MediaChunk chunk; reader.next(chunk);
        });
    }
    rejects([] {
        transcribe::MediaReader reader([](auto&) { return false; }, {});
        transcribe::MediaChunk chunk; reader.next(chunk);
    });
    // Lookahead stays bounded even on a stream of unlimited duration.
    std::size_t decoded = 0;
    auto lifetime = std::make_shared<int>(0);
    std::weak_ptr<int> weak = lifetime;
    {
        transcribe::MediaReader reader([&, owned = lifetime](auto& frame) {
            if (decoded == 10000) return false;
            ++decoded;
            frame = transcribe::AudioFrame{std::vector<float>(16000, .25F), 16000, {}};
            return true;
        }, {});
        lifetime.reset();
        transcribe::MediaChunk chunk;
        require(reader.next(chunk), "lazy first window");
        require(decoded == 31 && chunk.audio.size() == 480000 && chunk.start_seconds == 0, "read ahead");
    }
    require(weak.expired(), "source ownership not released on early stop");
    std::cout << "duration, validation, 30-second ceiling, lazy read and early-stop contracts passed\n";
}

} // namespace

int main(int argc, char**) {
    try {
        if (argc == 1) contracts();
        else throw std::runtime_error("invalid test arguments");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
