#include <spectral_speech_gate/preprocessor.hpp>

#include <iostream>
#include <vector>

// Small public-header consumer. The upstream native parity executable supplies
// the complete 16-case numerical and VAD contract for this same library build.
int main() {
    using namespace spectral_speech_gate;
    const std::vector<float> input(160, 0.125F);
    Preprocessor preprocessor(false);
    const auto result = preprocessor.process(input, target_sample_rate);
    if (result.audio != input || result.noise_reduction != NoiseReduction::disabled ||
        result.speech.speech_frames != 0 || result.speech.total_frames != 0 ||
        result.speech.max_run != 0 || result.speech.used_hangover) {
        std::cerr << "Public SSG consumer bypass contract failed\n";
        return 1;
    }
    std::cout << "SSG public consumer: 160 samples, bypass, exact statistics\n";
}
