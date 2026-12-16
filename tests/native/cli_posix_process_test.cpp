#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <poll.h>
#include <pty.h>
#include <stdexcept>
#include <string_view>
#include <sys/wait.h>
#include <unistd.h>

namespace {
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
struct InputPipe {
    int descriptors[2]{-1, -1};
    explicit InputPipe(std::string_view text) {
        require(pipe(descriptors) == 0, "input pipe failed");
        if (write(descriptors[1], text.data(), text.size()) != static_cast<ssize_t>(text.size())) {
            close(descriptors[0]); close(descriptors[1]);
            throw std::runtime_error("input fixture write failed");
        }
    }
    void eof() { close(descriptors[1]); descriptors[1] = -1; }
    ~InputPipe() { for (const int fd : descriptors) if (fd >= 0) close(fd); }
};
struct Child {
    pid_t pid = -1;
    int terminal = -1;
    std::string capture;
    ~Child() { if (pid > 0) { kill(pid, SIGKILL); waitpid(pid, nullptr, 0); } if (terminal >= 0) close(terminal); }
    void until(const std::string& needle) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (capture.find(needle) == std::string::npos && std::chrono::steady_clock::now() < deadline) {
            pollfd descriptor{terminal, POLLIN, 0};
            if (poll(&descriptor, 1, 100) <= 0) continue;
            char buffer[2048]; const auto count = read(terminal, buffer, sizeof(buffer));
            if (count <= 0) break;
            capture.append(buffer, static_cast<std::size_t>(count));
        }
        if (capture.find(needle) == std::string::npos) throw std::runtime_error("Missing PTY event " + needle + ": " + capture);
    }
    int finish(const char* phase) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        int status = 0;
        while (std::chrono::steady_clock::now() < deadline) {
            if (waitpid(pid, &status, WNOHANG) == pid) { pid = -1; return WIFEXITED(status) ? WEXITSTATUS(status) : -1; }
            usleep(10000);
        }
        std::ifstream wait_state("/proc/" + std::to_string(pid) + "/wchan");
        std::string state; std::getline(wait_state, state);
        throw std::runtime_error(std::string("Child did not settle after external SIGINT; phase=") + phase +
                                 "; kernel_wait=" + (state.empty() ? "unknown" : state) +
                                 "; PTY=" + capture.substr(capture.size() > 4096 ? capture.size() - 4096 : 0));
    }
};
void spawn(Child& child, const std::string& executable, const std::filesystem::path& media,
           const std::filesystem::path& profile, bool overwrite, bool prompt_boundary = false,
           const InputPipe* input = nullptr, bool input_error = false) {
    child.pid = forkpty(&child.terminal, nullptr, nullptr, nullptr);
    require(child.pid >= 0, "forkpty failed");
    if (child.pid == 0) {
        setenv("TRANSCRIBE_TEST_PREPARE_DELAY_MS", "350", 1);
        if (prompt_boundary) setenv("TRANSCRIBE_TEST_INTERRUPT_PROMPT", "1", 1);
        else unsetenv("TRANSCRIBE_TEST_INTERRUPT_PROMPT");
        if (input_error) setenv("TRANSCRIBE_TEST_STDIN_ERROR", "1", 1);
        else unsetenv("TRANSCRIBE_TEST_STDIN_ERROR");
        if (input) {
            if (dup2(input->descriptors[0], STDIN_FILENO) < 0) _exit(126);
            if (input->descriptors[0] != STDIN_FILENO) close(input->descriptors[0]);
            close(input->descriptors[1]);
        }
        if (overwrite) execl(executable.c_str(), executable.c_str(), media.c_str(), "--yes", "--profile", "--profile-output", profile.c_str(), static_cast<char*>(nullptr));
        else execl(executable.c_str(), executable.c_str(), media.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
}
std::string read_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
} // namespace
int main(int argc, char** argv) {
    try {
        require(argc == 3, "Expected CLI and work directory");
        const std::filesystem::path root = argv[2];
        std::filesystem::remove_all(root); std::filesystem::create_directories(root);
        const auto media = root / "speech.wav", transcript = root / "speech.srt", profile = root / "profile.svg";
        { std::ofstream out(media); out << "slow"; }
        { std::ofstream out(transcript); out << "original"; }
        {
            Child child; spawn(child, argv[1], media, profile, false);
            child.until("Overwrite? (Y/n)"); kill(child.pid, SIGINT);
            require(child.finish("prompt") == 130, "Blocked overwrite prompt did not cancel with exit130");
            require(read_file(transcript) == "original", "Prompt interruption changed original");
        }
        {
            Child child; spawn(child, argv[1], media, profile, true);
            child.until("\rPreparing model (");
            child.until("\r1/1 speech.wav 3.00/65.00s");
            kill(child.pid, SIGINT);
            require(child.finish("active") == 130, "Active transcription did not cancel with exit130");
            require(read_file(transcript) == "original", "Active interruption changed original");
            require(read_file(profile).find("<svg") != std::string::npos, "Profile did not finalize on external interrupt");
        }
        {
            Child child; spawn(child, argv[1], media, profile, false, true);
            child.until("Overwrite? (Y/n)");
            require(child.finish("prompt-boundary") == 130, "Prompt-boundary SIGINT did not cancel with exit130");
            require(read_file(transcript) == "original", "Prompt-boundary interruption changed original");
        }
        { std::ofstream out(media); out << "good"; }
        for (const auto* answer : {"maybe\ny\n", "y", ""}) {
            { std::ofstream out(transcript); out << "original"; }
            InputPipe input(answer);
            Child child; spawn(child, argv[1], media, profile, false, false, &input);
            input.eof();
            child.until("Overwrite? (Y/n)");
            require(child.finish("redirected-answer") == 0, "Redirected answer changed exit status");
            const auto expected = *answer ? "1\n00:00:00,250 --> 00:00:01,500\ncaff\xc3\xa8\n\n" : "original";
            require(read_file(transcript) == expected, "Multiple answers or partial/empty EOF changed overwrite semantics");
        }
        {
            { std::ofstream out(transcript); out << "original"; }
            InputPipe input("y");
            Child child; spawn(child, argv[1], media, profile, false, false, &input, true);
            input.eof();
            child.until("TEST injected stdin EIO after partial answer");
            require(child.finish("partial-answer-read-error") == 0, "Read-error skip changed exit status");
            require(read_file(transcript) == "original", "Hard read error authorized a partial affirmative");
        }
        for (const auto& file : std::filesystem::directory_iterator(root)) require(!file.path().filename().string().starts_with(".transcribe-"), "Incomplete output remains");
        std::cout << "PASS external/injected-boundary SIGINT; redirected answers, EOF and EIO; TTY progress; atomic/profile cleanup\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << "FAIL POSIX CLI process: " << error.what() << '\n'; return 1; }
}
