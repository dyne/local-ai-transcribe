#include "media_decode.hpp"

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

void contracts() {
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
    // A window pulls exactly the needed frames, never the rest of the stream.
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
        require(decoded == 30 && chunk.audio.size() == 480000 && chunk.start_seconds == 0, "read ahead");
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
