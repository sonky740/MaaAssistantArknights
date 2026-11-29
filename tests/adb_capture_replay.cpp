#include "Controller/AdbController.h"
#include "Controller/Platform/AdbLiteIO.h"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <iostream>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <thread>
#include <zlib.h>

namespace
{
using namespace std::chrono_literals;
using Method = asst::AdbController::AdbProperty::ScreencapMethod;
const std::string png_template = "[Adb] -s [AdbSerial] exec-out screencap -p";

std::string_view method_name(Method method)
{
    switch (method) {
    case Method::RawExecOut:
        return "RawExecOut";
    case Method::RawWithGzip:
        return "RawWithGzip";
    case Method::Encode:
        return "Encode";
    default:
        return "unrecognized";
    }
}

int fail(std::string_view reason)
{
    std::cerr << "FAIL " << reason << '\n';
    return 1;
}

std::string gzip_frame(const std::string& raw)
{
    z_stream stream {};
    if (deflateInit2(&stream, 1, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
        throw std::runtime_error("deflateInit2");
    }
    std::string gzip(deflateBound(&stream, raw.size()), '\0');
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(raw.data()));
    stream.avail_in = static_cast<uInt>(raw.size());
    stream.next_out = reinterpret_cast<Bytef*>(gzip.data());
    stream.avail_out = static_cast<uInt>(gzip.size());
    const auto result = deflate(&stream, Z_FINISH);
    gzip.resize(stream.total_out);
    deflateEnd(&stream);
    if (result != Z_STREAM_END) {
        throw std::runtime_error("deflate");
    }
    return gzip;
}

class ReplayTransport final : public asst::AdbLiteIO
{
public:
    ReplayTransport(const cv::Mat& image, const std::string& executable) :
        AdbLiteIO(nullptr),
        raw_command(asst::AdbController::local_raw_command(executable, "127.0.0.1:5555", png_template))
    {
        cv::Mat rgba;
        cv::cvtColor(image, rgba, cv::COLOR_BGR2RGBA);
        const uint32_t header[] = { static_cast<uint32_t>(rgba.cols), static_cast<uint32_t>(rgba.rows), 1 };
        raw.assign(reinterpret_cast<const char*>(header), sizeof(header));
        raw.append(reinterpret_cast<const char*>(rgba.data), rgba.total() * rgba.elemSize());
        gzip = gzip_frame(raw);
        std::vector<uchar> encoded;
        cv::imencode(".png", image, encoded);
        png.assign(encoded.begin(), encoded.end());
    }

    std::optional<int> call_command(
        const std::string& cmd,
        bool by_socket,
        std::string& out,
        std::string& sock,
        int64_t timeout,
        std::chrono::steady_clock::time_point start) override
    {
        if (cmd == raw_command) {
            ++raw_calls;
            if (hang_raw) {
                return AdbLiteIO::call_command(cmd, by_socket, out, sock, timeout, start);
            }
            std::this_thread::sleep_for(raw_delay);
            out = raw;
            return 0;
        }
        if (cmd == "gzip") {
            std::this_thread::sleep_for(gzip_delay);
            out = gzip;
            return 0;
        }
        if (cmd == "png") {
            if (!png_enabled) {
                return 1;
            }
            std::this_thread::sleep_for(png_delay);
            out = png;
            return 0;
        }
        throw std::runtime_error("unexpected command");
    }

    std::string raw_command;
    std::string raw;
    std::string gzip;
    std::string png;
    int raw_calls = 0;
    bool hang_raw = false;
    bool png_enabled = true;
    std::chrono::milliseconds raw_delay { 0 }, gzip_delay { 65 }, png_delay { 90 };
};
}

int main(int argc, char** argv)
{
    if (argc == 5 && std::string_view(argv[1]) == "-s" && std::string_view(argv[3]) == "exec-out" &&
        std::string_view(argv[4]) == "screencap") {
        std::this_thread::sleep_for(20s);
        return 0;
    }
    if (argc != 2) {
        std::cerr << "Usage: adb_capture_replay RECORDED_SCREEN_PNG\n";
        return 2;
    }
    cv::Mat image = cv::imread(argv[1]);
    if (image.empty()) {
        std::cerr << "Could not read captured frame: " << argv[1] << '\n';
        return 2;
    }
    cv::resize(image, image, { 1280, 720 }, 0, 0, cv::INTER_AREA);
    const auto transport = std::make_shared<ReplayTransport>(image, std::filesystem::absolute(argv[0]).string());
    if (transport->raw_command.empty()) {
        return fail("local loopback command is empty");
    }
    if (!asst::AdbController::local_raw_command("fake", "192.168.1.2:5555", png_template).empty()) {
        return fail("remote connection accepted");
    }
    if (!asst::AdbController::local_raw_command("fake", "127.0.0.1:5555", "adb shell screencap -d 1 -p").empty()) {
        return fail("custom display capture accepted");
    }
    if (asst::AdbController::local_raw_command("a'b c", "localhost:5555", png_template) !=
        "exec 'a'\\''b c' -s 'localhost:5555' exec-out screencap") {
        return fail("ADB executable quoting");
    }

    std::string benchmark;
    bool benchmark_matches_costs = false;
    asst::AdbController controller(
        [&](asst::AsstMsg, const json::value& event, asst::Assistant*) {
            if (event.get("what", "") == "FastestWayToScreencap") {
                const auto& details = event.at("details");
                benchmark = details.to_string();
                const auto chosen_cost = details.at("cost").as_integer();
                benchmark_matches_costs = false;
                for (const auto& candidate : details.at("alternatives").as_array()) {
                    const auto& cost = candidate.at("cost").as_string();
                    if (cost == "???") {
                        continue;
                    }
                    const auto measured = std::stoll(cost);
                    if (measured < chosen_cost) {
                        benchmark_matches_costs = false;
                        break;
                    }
                    if (candidate.at("method").as_string() == details.at("method").as_string()) {
                        benchmark_matches_costs = chosen_cost == measured;
                    }
                }
            }
        },
        nullptr,
        asst::PlatformType::AdbLite);
    controller.m_platform_io = transport;
    controller.m_width = image.cols;
    controller.m_height = image.rows;
    controller.m_adb.screencap_raw_with_gzip = "gzip";
    controller.m_adb.screencap_encode = "png";
    controller.m_last_fps_check_time = std::chrono::steady_clock::now();
    auto capture = [&](std::string_view scenario, std::initializer_list<Method> allowed) {
        cv::Mat frame;
        const bool captured = controller.screencap(frame);
        const auto actual = controller.m_adb.screencap_method;
        const auto error =
            frame.size() == image.size() && frame.type() == image.type() ? cv::norm(image, frame, cv::NORM_INF) : -1.0;
        if (captured && benchmark_matches_costs && std::ranges::find(allowed, actual) != allowed.end() && error == 0 &&
            !controller.m_connection_expired) {
            return true;
        }
        std::cerr << "FAIL " << scenario << ", expected";
        for (auto method : allowed) {
            std::cerr << ' ' << method_name(method);
        }
        std::cerr << ", selected " << method_name(actual) << ", captured " << captured << ", pixel difference " << error
                  << ", expired " << controller.m_connection_expired << ", last benchmark " << benchmark << '\n';
        return false;
    };
    auto probe = [&] {
        controller.m_adb.screencap_method = Method::UnknownYet;
        controller.m_adb.screencap_raw_exec_out = transport->raw_command;
    };
    probe();
    if (!capture("initial selection", { Method::RawExecOut }) ||
        !capture("12-byte raw frame", { Method::RawExecOut })) {
        return 1;
    }
    const auto original = transport->raw;
    transport->raw.insert(12, 4, '\0');
    if (!capture("16-byte raw frame", { Method::RawExecOut })) {
        return 1;
    }
    transport->raw = original;
    transport->raw[8] = 2;
    transport->raw.back() = 0;
    if (!capture("RGBX frame", { Method::RawExecOut })) {
        return 1;
    }
    transport->raw = original;
    transport->raw[8] = 4;
    if (!capture("invalid pixel format fallback", { Method::RawWithGzip, Method::Encode })) {
        return 1;
    }
    const int previous_calls = transport->raw_calls;
    if (!capture("capture after fallback", { Method::RawWithGzip, Method::Encode })) {
        return 1;
    }
    if (previous_calls != transport->raw_calls) {
        return fail("disabled raw command was invoked again");
    }
    probe();
    transport->png_enabled = false;
    transport->raw = "short";
    if (!capture("truncated header with gzip as sole alternative", { Method::RawWithGzip })) {
        return 1;
    }
    probe();
    transport->raw = original;
    transport->png_enabled = true;
    transport->raw_delay = 900ms;
    if (!capture("slow raw path", { Method::RawWithGzip, Method::Encode })) {
        return 1;
    }
    probe();
    transport->raw_delay = 0ms;
    if (!capture("raw enabled before stalled transport", { Method::RawExecOut })) {
        return 1;
    }
    transport->hang_raw = true;
    const auto start = std::chrono::steady_clock::now();
    const auto cpu = std::clock();
    if (!capture("stalled raw fallback", { Method::RawWithGzip, Method::Encode })) {
        return 1;
    }
    const auto elapsed = std::chrono::steady_clock::now() - start;
    const auto cpu_ms = 1000.0 * (std::clock() - cpu) / CLOCKS_PER_SEC;
    std::cout << "Mock stalled capture and fallback: "
              << std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() << " ms, process CPU " << cpu_ms
              << " ms\n";
    if (elapsed < 5s || elapsed >= 10s || cpu_ms > 2000) {
        return fail("timeout or CPU bound exceeded");
    }
    std::cout << "PASS raw selection, gzip fallback, decoded pixels and bounded waiting\n";
}
