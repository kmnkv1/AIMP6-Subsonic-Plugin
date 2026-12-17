#include "PlaybackTracker.h"

#include <algorithm>

void PlaybackTracker::OnTrackStarted(const std::wstring& songId, double durationSeconds, double positionSeconds) {
    if (songId == songId_) {
        // AIMP reports the same track more than once (stream start, then file info).
        if (durationSeconds > 0.0) {
            durationSeconds_ = durationSeconds;
        }
        return;
    }
    songId_ = songId;
    durationSeconds_ = durationSeconds;
    lastPosition_ = positionSeconds;
    listenedSeconds_ = 0.0;
    submitted_ = false;
    if (!songId_.empty() && sender_) {
        sender_(songId_, false);
    }
}

void PlaybackTracker::OnPosition(double positionSeconds, double durationSeconds) {
    if (songId_.empty() || submitted_) {
        return;
    }
    if (durationSeconds > 0.0) {
        durationSeconds_ = durationSeconds;
    }
    // Position updates arrive about once a second; a bigger jump is a seek, not listening.
    const double step = positionSeconds - lastPosition_;
    lastPosition_ = positionSeconds;
    if (step > 0.0 && step <= 3.0) {
        listenedSeconds_ += step;
    }
    if (listenedSeconds_ >= Threshold(durationSeconds_)) {
        submitted_ = true;
        if (sender_) {
            sender_(songId_, true);
        }
    }
}

void PlaybackTracker::OnTrackEnded() {
    songId_.clear();
}

double PlaybackTracker::Threshold(double durationSeconds) {
    return durationSeconds > 0.0 ? std::min(240.0, durationSeconds / 2.0) : 240.0;
}
