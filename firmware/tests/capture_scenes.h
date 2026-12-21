// Synthetic scenes for the capture mode tests: dark noisy room + lamp, screen content (1280×720)
// projected in perspective on real corners, picture rendered as I420 like the camera
// (YU12, 640×480).
#pragma once
#include "../src/model.h"
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <vector>

// Real corners measured on a device (A, B, C, D sorted: bottom-left, top-left, top-right, bottom-right)
static const cv::Point CORNERS[4] = {{78, 322}, {173, 173}, {475, 121}, {620, 278}};

enum Content { GRADIENT, SIDES, MIRE, BLOBS, LETTERBOX, PILLARBOX, BLACK_SCREEN, WHITE_SCREEN, LETTERBOX_LOGO, LETTERBOX_GLOW };

// Solid colours per side (BGR): left red, top green, right blue, bottom yellow; grey centre
static const cv::Scalar SIDE_BGR[4] = {cv::Scalar(30, 30, 220), cv::Scalar(40, 200, 40), cv::Scalar(210, 60, 20), cv::Scalar(20, 200, 220)};

static cv::Mat makeContent(Content kind, int seed)
{
    const int CW = 1280, CH = 720;
    cv::Mat m(CH, CW, CV_8UC3, cv::Scalar(0, 0, 0));
    switch (kind) {
    case GRADIENT:
        for (int y = 0; y < CH; ++y)
            for (int x = 0; x < CW; ++x)
                m.at<cv::Vec3b>(y, x) = cv::Vec3b(uint8_t(255 * x / CW), uint8_t(255 * y / CH), uint8_t(255 - 200 * x / CW));
        break;
    case SIDES:
        m.setTo(cv::Scalar(128, 128, 128));
        cv::rectangle(m, cv::Rect(0, 0, CW / 3, CH), SIDE_BGR[0], -1);
        cv::rectangle(m, cv::Rect(CW * 2 / 3, 0, CW / 3, CH), SIDE_BGR[2], -1);
        cv::rectangle(m, cv::Rect(CW / 3, 0, CW / 3, CH / 3), SIDE_BGR[1], -1);
        cv::rectangle(m, cv::Rect(CW / 3, CH * 2 / 3, CW / 3, CH / 3), SIDE_BGR[3], -1);
        break;
    case MIRE: { // colour bars + checkerboard
        static const cv::Scalar bars[8] = {{255, 255, 255}, {0, 255, 255}, {255, 255, 0}, {0, 255, 0},
                                           {255, 0, 255}, {0, 0, 255}, {255, 0, 0}, {0, 0, 0}};
        for (int i = 0; i < 8; ++i) cv::rectangle(m, cv::Rect(i * CW / 8, 0, CW / 8, CH * 2 / 3), bars[i], -1);
        for (int y = CH * 2 / 3; y < CH; y += 40)
            for (int x = 0; x < CW; x += 40)
                if (((x + y) / 40) & 1) cv::rectangle(m, cv::Rect(x, y, 40, 40), cv::Scalar(230, 230, 230), -1);
        break;
    }
    case BLOBS: {
        cv::RNG rng(uint64_t(seed) * 7919 + 1);
        m.setTo(cv::Scalar(rng.uniform(0, 255), rng.uniform(0, 255), rng.uniform(0, 255)));
        for (int i = 0; i < 25; ++i)
            cv::circle(m, cv::Point(rng.uniform(0, CW), rng.uniform(0, CH)), rng.uniform(40, 260),
                       cv::Scalar(rng.uniform(0, 255), rng.uniform(0, 255), rng.uniform(0, 255)), -1);
        cv::GaussianBlur(m, m, cv::Size(0, 0), 25);
        break;
    }
    case LETTERBOX: // 2.39:1 film: black bars top and bottom (~13 %)
        m = makeContent(BLOBS, seed);
        cv::rectangle(m, cv::Rect(0, 0, CW, 95), cv::Scalar(0, 0, 0), -1);
        cv::rectangle(m, cv::Rect(0, CH - 95, CW, 95), cv::Scalar(0, 0, 0), -1);
        break;
    case PILLARBOX: // 4:3 in 16:9: black bars left and right (12.5 %)
        m = makeContent(BLOBS, seed);
        cv::rectangle(m, cv::Rect(0, 0, 160, CH), cv::Scalar(0, 0, 0), -1);
        cv::rectangle(m, cv::Rect(CW - 160, 0, 160, CH), cv::Scalar(0, 0, 0), -1);
        break;
    case LETTERBOX_LOGO: // the same, with a white channel logo in the top bar and a subtitle line in the bottom one
        m = makeContent(LETTERBOX, seed);
        cv::rectangle(m, cv::Rect(CW - 150, 20, 110, 55), cv::Scalar(240, 240, 240), -1);
        for (int x = CW / 2 - 160; x < CW / 2 + 160; x += 12) cv::rectangle(m, cv::Rect(x, CH - 60, 4, 26), cv::Scalar(240, 240, 240), -1); // a short line of text
        break;
    case LETTERBOX_GLOW: // the same, with the wall lit by the LEDs reaching the screen's top edge (one line, as on the box)
        m = makeContent(LETTERBOX, seed);
        cv::rectangle(m, cv::Rect(0, 0, CW, 4), cv::Scalar(40, 40, 40), -1);
        break;
    case BLACK_SCREEN: break;
    case WHITE_SCREEN: m.setTo(cv::Scalar(235, 235, 235)); break;
    }
    return m;
}

// Real corners (bottom-left, top-left, top-right, bottom-right) for orientation J (1..4)
static std::vector<cv::Point2f> realCorners(int orientation)
{
    const int rot = orientation - 1;
    std::vector<cv::Point2f> r(4);
    for (int i = 0; i < 4; ++i) r[i] = cv::Point2f(CORNERS[(i + rot) % 4]);
    return r;
}

// BGR 640×480 camera scene: room + projected screen
static cv::Mat makeScene(Content kind, int seed, int orientation = 1)
{
    cv::Mat scene(480, 640, CV_8UC3);
    cv::RNG rng(uint64_t(seed) + 12345);
    rng.fill(scene, cv::RNG::NORMAL, cv::Scalar(20, 20, 24), cv::Scalar(4, 4, 4));
    cv::circle(scene, cv::Point(40, 60), 25, cv::Scalar(200, 200, 200), -1); // lamp outside the screen
    const cv::Mat content = makeContent(kind, seed);
    const std::vector<cv::Point2f> src = {cv::Point2f(0, 720), cv::Point2f(0, 0), cv::Point2f(1280, 0), cv::Point2f(1280, 720)};
    const cv::Mat h = cv::getPerspectiveTransform(src, realCorners(orientation));
    cv::Mat warped, mask;
    cv::warpPerspective(content, warped, h, scene.size(), cv::INTER_AREA);
    cv::warpPerspective(cv::Mat(720, 1280, CV_8UC1, cv::Scalar(255)), mask, h, scene.size(), cv::INTER_NEAREST);
    warped.copyTo(scene, mask);
    return scene;
}

// BGR -> I420 (YU12) like the camera driver: (h × 3/2) × w, CV_8UC1
static cv::Mat toI420(const cv::Mat &bgr)
{
    cv::Mat yuv;
    cv::cvtColor(bgr, yuv, cv::COLOR_BGR2YUV_I420);
    return yuv;
}

static DeviceConfig captureConfig(int left, int top, int right, int bottom, int orientation = 1, bool bars = true)
{
    DeviceConfig c;
    c.cLeftLED = left; c.cTopLED = top; c.cRightLED = right; c.cBottomLED = bottom;
    c.screenTrackA = Point(CORNERS[0].x, CORNERS[0].y);
    c.screenTrackB = Point(CORNERS[1].x, CORNERS[1].y);
    c.screenTrackC = Point(CORNERS[2].x, CORNERS[2].y);
    c.screenTrackD = Point(CORNERS[3].x, CORNERS[3].y);
    c.tvOrientation = orientation;
    c.blackBars = bars;
    return c;
}
