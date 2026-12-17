#pragma once

#include <functional>
#include <string>

// Decides when a Subsonic track counts as played. Pure logic: the plugin feeds
// it player events and supplies the function that talks to the server.
//
// "Now playing" is reported once per started track. A play is submitted once,
// after the track has actually been heard for half its length or four minutes,
// whichever comes first. Stopping or skipping earlier submits nothing, and
// seeking forward does not count as listening.
class PlaybackTracker {
public:
    using Sender = std::function<void(const std::wstring& songId, bool submission)>;

    explicit PlaybackTracker(Sender sender) : sender_(std::move(sender)) {}

    // An empty id means the player moved to something that is not a Subsonic track.
    void OnTrackStarted(const std::wstring& songId, double durationSeconds, double positionSeconds);
    void OnPosition(double positionSeconds, double durationSeconds);
    void OnTrackEnded();

    bool IsTracking() const { return !songId_.empty(); }
    static double Threshold(double durationSeconds);

private:
    Sender sender_;
    std::wstring songId_;
    double durationSeconds_{0.0};
    double lastPosition_{0.0};
    double listenedSeconds_{0.0};
    bool submitted_{false};
};
