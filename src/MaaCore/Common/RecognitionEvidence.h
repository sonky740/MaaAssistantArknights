#pragma once

#include <algorithm>
#include <atomic>
#include <deque>
#include <mutex>

#include <meojson/json.hpp>

#include "MaaUtils/NoWarningCV.hpp"

namespace asst
{
class RecognitionEvidence
{
public:
    std::atomic_bool enabled = false;
    std::atomic_int active_task = 0;

    void observe(int id, const cv::Mat& frame, std::string matched, std::vector<std::string> text)
    {
        std::scoped_lock lock(m_mutex);
        if (!id || id != active_task || frame.empty()) {
            return;
        }
        if (m_frames.empty() || m_frames.back().id != id) {
            m_frames.emplace_back();
            if (m_frames.size() > 5) {
                m_frames.pop_front();
            }
        }
        m_frames.back() = { id, frame, std::move(matched), std::move(text) };
    }

    std::vector<unsigned char> encode(int id) const
    {
        Frame snapshot;
        {
            std::scoped_lock lock(m_mutex);
            const auto it = std::ranges::find(m_frames, id, &Frame::id);
            if (it == m_frames.end()) {
                return {};
            }
            snapshot = *it;
        }
        std::vector<unsigned char> jpeg;
        if (!cv::imencode(".jpg", snapshot.image, jpeg, { cv::IMWRITE_JPEG_QUALITY, 80 })) {
            return {};
        }
        const json::value metadata =
            json::object { { "taskID", id }, { "matched", snapshot.matched }, { "ocr", json::array(snapshot.text) } };
        const std::string header = metadata.to_string();
        std::vector<unsigned char> result;
        result.reserve(header.size() + 1 + jpeg.size());
        result.insert(result.end(), header.begin(), header.end());
        result.push_back('\n');
        result.insert(result.end(), jpeg.begin(), jpeg.end());
        return result;
    }

private:
    struct Frame
    {
        int id = 0;
        cv::Mat image;
        std::string matched;
        std::vector<std::string> text;
    };

    mutable std::mutex m_mutex;
    std::deque<Frame> m_frames;
};
}
