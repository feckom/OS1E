#pragma once

// The visible countdown before a camera look. The camera and the clock come in as functions,
// so cancellation, failures and teardown are testable without a device.

#include <functional>
#include <string>

namespace os1e {

struct CountdownCamera {
    std::function<void()> open;            // starts the live feed
    std::function<void()> close;           // releases it; called on every path once opened
    std::function<unsigned()> frames;      // increases with each new frame; 0 before the first
    std::function<bool()> failed;
    std::function<std::string()> blocked;  // why looking is no longer allowed, or empty
    std::function<bool()> cancelled;       // the turn is no longer wanted
    std::function<bool(std::string&)> capture; // saves the final frame
    std::function<void(int)> show;         // seconds left; 0: take the preview away
    std::function<unsigned long long()> now; // milliseconds
    std::function<void()> wait;            // a short pause, not on the UI thread
};

constexpr unsigned long long kCountdownMs = 3000, kFirstFrameMs = 6000, kStalledMs = 2000;

inline bool RunCountdown(const CountdownCamera& camera, std::string& error) {
    const std::string refused = camera.blocked();
    if (camera.cancelled() || !refused.empty()) {
        error = refused.empty() ? "The request was cancelled." : refused;
        return false; // the camera was never opened
    }
    struct Feed {
        const CountdownCamera& c;
        ~Feed() {
            c.show(0);
            c.close();
        }
    } feed{ camera };
    camera.open();
    const unsigned long long opened = camera.now();
    unsigned long long started = 0, fresh = opened;
    unsigned seen = 0;
    for (;;) {
        if (camera.cancelled()) {
            error = "The request was cancelled.";
            return false;
        }
        error = camera.blocked();
        if (!error.empty()) return false;
        const unsigned long long now = camera.now();
        const unsigned frames = camera.frames();
        if (frames != seen) {
            seen = frames;
            fresh = now;
            if (!started) started = now; // three full seconds of picture
        }
        if (camera.failed() || now - fresh > (started ? kStalledMs : kFirstFrameMs)) {
            error = "The camera stopped delivering a picture. It may be disconnected or in use.";
            return false;
        }
        if (started) {
            if (now - started >= kCountdownMs) break;
            camera.show(static_cast<int>((kCountdownMs - (now - started) + 999) / 1000));
        }
        camera.wait();
    }
    if (!camera.capture(error)) return false;
    if (camera.cancelled()) {
        error = "The request was cancelled.";
        return false;
    }
    return true;
}

} // namespace os1e
