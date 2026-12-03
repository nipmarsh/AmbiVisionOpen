// Automatic search of the 4 screen corners (command 81 / CALIBRATE={screen}), on the device.
// Two maps are tried over a series of frames (LEDs off during the measurement):
//   1. motion: temporal standard deviation of luminance — the area where the picture changes (video);
//   2. brightness: mean — the screen shows white (same idea as tools/detect-ref.js).
// Then: Otsu threshold, opening/closing, most "screen-like" component, convex hull, maximum-area
// quadrilateral, refinement by local tangents (fisheye lens) on a 320-wide working map (camera aspect),
// then SUB-PIXEL refinement at full resolution.
#pragma once
#include "model.h"
#include <opencv2/core.hpp>
#include <string>
#include <vector>

struct ScreenResult {
    bool ok = false;
    Point corners[4];        // A, B, C, D sorted like sortCoordinates (image STRETCHED to 640×480)
    cv::Point2f cam[4];      // same corners, same order, in pixels of the analysed image (sub-pixel)
    int camW = 0, camH = 0;  // size of that image
    float confidence = 0;
    std::string method;      // "motion" or "brightness"
    std::string reason;
};

// Temporal luminance statistics at FULL resolution, accumulated frame by frame (camera Y plane: no colour
// conversion and no frame series to keep)
struct ScreenStats {
    cv::Mat sum, sq; // CV_32F, image size
    int n = 0;
    void add(const cv::Mat &gray8);
};
ScreenResult findScreen(const ScreenStats &st);
// Convenience / tests: series of frames (BGR, BGRA or grey), accumulated then analysed
ScreenResult findScreen(const std::vector<cv::Mat> &framesBgr);
