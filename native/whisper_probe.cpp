// Minimal SDK experiment: consume one already-preprocessed 16 kHz mono window.
#include <openvino/genai/version.hpp>
#include <openvino/genai/whisper_pipeline.hpp>
#include <openvino/openvino.hpp>
#include "openvino_runtime.hpp"

#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
std::string json_string(const std::string& value) {
    std::ostringstream out;
    out << '"';
    for (unsigned char c : value) {
        switch (c) {
        case '"': out << "\\\""; break;
        case '\\': out << "\\\\"; break;
        case '\n': out << "\\n"; break;
        case '\r': out << "\\r"; break;
        case '\t': out << "\\t"; break;
        default:
            if (c < 0x20) {
                out << "\\u" << std::hex << std::setw(4) << std::setfill('0') << unsigned(c) << std::dec;
            } else {
                out << char(c);
            }
        }
    }
    out << '"';
    return out.str();
}

std::vector<float> read_audio(const std::filesystem::path& path) {
    static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
    static_assert(std::endian::native == std::endian::little);
    const auto bytes = std::filesystem::file_size(path);
    if (bytes == 0 || bytes % sizeof(float) || bytes > 30 * 16000 * sizeof(float)) {
        throw std::runtime_error("Audio must contain 1..480000 little-endian float32 samples");
    }
    std::vector<float> audio(static_cast<std::size_t>(bytes / sizeof(float)));
    std::ifstream input(path, std::ios::binary);
    if (!input.read(reinterpret_cast<char*>(audio.data()), static_cast<std::streamsize>(bytes))) {
        throw std::runtime_error("Cannot read the complete audio window");
    }
    for (float sample : audio) {
        if (!std::isfinite(sample)) {
            throw std::runtime_error("Preprocessed audio contains non-finite samples");
        }
    }
    return audio;
}

std::unique_ptr<ov::genai::WhisperPipeline> make_pipeline(
    const std::filesystem::path& model, const std::string& device,
    const std::filesystem::path& cache, bool& fallback, const std::string& profile) {
    const auto observer = [](const transcribe::PipelineEvent& event) {
            if (event.error) {
                std::cerr << (event.attempt.static_pipeline ? "static_error=" : "fallback_error=") << *event.error << '\n';
            } else {
                const auto bytes = event.attempt.cache_dir.u8string();
                std::cerr << "attempt=" << (event.attempt.static_pipeline ? "static" : "fallback")
                          << " device=" << event.attempt.device << " cache=" << std::string(bytes.begin(), bytes.end()) << '\n';
            }
        };
    if (profile != "default") {
        // Test-only, explicitly requested experiments. The public CLI and the
        // default probe continue to use the unchanged production constructor.
        std::unique_ptr<ov::genai::WhisperPipeline> pipe;
        const auto attempt = transcribe::create_pipeline_with_retry(model, device, cache,
            [&](const transcribe::PipelineAttempt& candidate) {
                std::filesystem::create_directories(candidate.cache_dir);
                const auto bytes = candidate.cache_dir.u8string();
                ov::AnyMap properties{{"CACHE_DIR", std::string(bytes.begin(), bytes.end())}};
                if (candidate.static_pipeline) properties.emplace("STATIC_PIPELINE", true);
                if (profile == "f32") properties.emplace(ov::hint::inference_precision(ov::element::f32));
                if (profile == "bf16") properties.emplace(ov::hint::inference_precision(ov::element::bf16));
                if (profile == "single-thread") properties.emplace(ov::inference_num_threads(1));
                pipe = std::make_unique<ov::genai::WhisperPipeline>(candidate.model_dir, candidate.device, properties);
            }, observer);
        fallback = !attempt.static_pipeline;
        return pipe;
    }
    auto result = transcribe::create_native_pipeline(model, device, cache, observer);
    fallback = !result.attempt.static_pipeline;
    return std::move(result.pipe);
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--help") {
        std::cout << "native-whisper-probe --model DIR --audio WINDOW.f32 --cache DIR "
                     "[--device CPU] [--language '<|en|>'] "
                     "[--diagnostic-profile default|f32|bf16|single-thread]\n";
        return 0;
    }
    try {
        std::map<std::string, std::string> options;
        for (int i = 1; i < argc; i += 2) {
            const std::string key = argv[i];
            if (key != "--model" && key != "--audio" && key != "--cache" &&
                key != "--device" && key != "--language" && key != "--diagnostic-profile") {
                throw std::runtime_error("Unknown option: " + key);
            }
            if (i + 1 == argc || !options.emplace(key, argv[i + 1]).second) {
                throw std::runtime_error("Missing value or duplicate option: " + key);
            }
        }
        for (const auto* key : {"--model", "--audio", "--cache"}) {
            if (!options.contains(key) || options.at(key).empty()) {
                throw std::runtime_error(std::string("Required option: ") + key);
            }
        }
        const auto audio = read_audio(options.at("--audio"));
        const auto device = options.contains("--device") ? options.at("--device") : "CPU";
        const auto profile = options.contains("--diagnostic-profile") ? options.at("--diagnostic-profile") : "default";
        if (profile != "default" && profile != "f32" && profile != "bf16" && profile != "single-thread") {
            throw std::runtime_error("Unknown diagnostic profile: " + profile);
        }
        if (profile != "default" && device != "CPU") {
            throw std::runtime_error("Diagnostic profiles require CPU");
        }
        bool fallback = false;
        auto pipe = make_pipeline(options.at("--model"), device, options.at("--cache"), fallback, profile);
        auto settings = pipe->get_generation_config();
        settings.task = "transcribe";
        settings.return_timestamps = true;
        if (options.contains("--language")) {
            settings.language = options.at("--language");
        }
        const auto result = pipe->generate(audio, settings);
        if (!result.texts.empty() && !result.texts.front().empty() && !result.chunks) {
            throw std::runtime_error("Whisper returned text without segment timestamps");
        }
        std::cout << std::setprecision(std::numeric_limits<double>::max_digits10)
                  << "{\n\"openvino_version\":" << json_string(ov::get_openvino_version().buildNumber)
                  << ",\n\"genai_version\":" << json_string(ov::genai::get_version().buildNumber)
                  << ",\n\"device\":" << json_string(device)
                  << ",\n\"sample_count\":" << audio.size()
                  << ",\n\"sample_rate\":16000,\n\"task\":\"transcribe\",\n\"return_timestamps\":true"
                  << ",\n\"language\":" << (settings.language ? json_string(*settings.language) : "null")
                  << ",\n\"cpu_fallback\":" << (fallback ? "true" : "false")
                  << ",\n\"diagnostic_profile\":" << json_string(profile)
                  << ",\n\"generation_defaults\":{\"do_sample\":" << (settings.do_sample ? "true" : "false")
                  << ",\"num_beams\":" << settings.num_beams << ",\"temperature\":" << settings.temperature
                  << ",\"rng_seed\":" << settings.rng_seed << ",\"max_new_tokens\":" << settings.max_new_tokens << '}'
                  << ",\n\"text\":" << json_string(result.texts.empty() ? "" : result.texts.front())
                  << ",\n\"segments\":[";
        bool first = true;
        for (const auto& segment : result.chunks.value_or(std::vector<ov::genai::WhisperDecodedResultChunk>{})) {
            if (!std::isfinite(segment.start_ts) || !std::isfinite(segment.end_ts)) {
                throw std::runtime_error("Whisper returned non-finite timestamps");
            }
            std::cout << (first ? "" : ",") << "{\"start\":" << static_cast<double>(segment.start_ts)
                      << ",\"end\":" << static_cast<double>(segment.end_ts)
                      << ",\"text\":" << json_string(segment.text) << '}';
            first = false;
        }
        std::cout << "]\n}\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "native-whisper-probe: " << error.what() << '\n';
        return 1;
    }
}
