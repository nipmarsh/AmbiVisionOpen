// Screen search test (OpenCV).
// Built for the target (static, OpenCV 4) by "sh tools/build-firmware.sh tests-cross" and run by
// "sh tools/test-firmware.sh"; alone: docker run --rm --platform linux/arm/v7
//   -v "$PWD/firmware/build/tests:/t" debian:trixie-slim /t/test_screen
// Synthetic 640×480 pictures: dark noisy room, fixed lamp, screen in perspective with real corners;
// case 1 video (motion), case 2 fixed white screen (brightness).
#include "../src/screenfinder.h"
#include "check.h"
#include <cmath>
#include <cstdlib>
#include <opencv2/imgproc.hpp>

static const cv::Point CORNERS[4] = {{78, 322}, {173, 173}, {475, 121}, {620, 278}};

// ANTI-ALIASED coverage (0..1) of a quadrilateral with CONTINUOUS vertices V (frame where pixel (x, y)
// covers [x, x+1[ × [y, y+1[): 4× rendering then mean reduction. Essential to judge a sub-pixel
// refinement (an all-or-nothing fill has a ±0.5 px blurry edge).
static cv::Mat coverage(int W, int H, const cv::Point2f V[4])
{
    cv::Mat hi(H * 4, W * 4, CV_8UC1, cv::Scalar(0));
    std::vector<cv::Point> q;
    for (int i = 0; i < 4; ++i) // OpenCV: integer coordinate = pixel centre; 2 fractional bits
        q.emplace_back(int(std::lround((4 * V[i].x - 0.5) * 4)), int(std::lround((4 * V[i].y - 0.5) * 4)));
    cv::fillConvexPoly(hi, q, cv::Scalar(255), cv::LINE_8, 2);
    cv::Mat lo, f;
    cv::resize(hi, lo, cv::Size(W, H), 0, 0, cv::INTER_AREA);
    lo.convertTo(f, CV_32F, 1.0 / 255);
    return f;
}
static cv::Point2f CV640[4];

static cv::Mat scene(int i, bool video)
{
    cv::Mat m(480, 640, CV_8UC3, cv::Scalar(18, 18, 22));
    cv::randn(m, cv::Scalar(20, 20, 24), cv::Scalar(4, 4, 4));
    cv::circle(m, cv::Point(40, 60), 25, cv::Scalar(200, 200, 200), -1); // lamp (fixed, outside the screen)
    static const cv::Mat cov = coverage(640, 480, CV640);
    cv::Mat content(480, 640, CV_8UC3);
    if (video) {
        // changing content: large moving colour areas
        content.setTo(cv::Scalar((i * 37) % 200 + 30, (i * 71) % 200 + 30, (i * 13) % 200 + 30));
        cv::rectangle(content, cv::Rect((i * 29) % 500, (i * 17) % 300, 180, 140), cv::Scalar(240, (i * 50) % 255, 40), -1);
    } else {
        content.setTo(cv::Scalar(235, 235, 235));
    }
    cv::Mat mf, cf, c3;
    m.convertTo(mf, CV_32FC3);
    content.convertTo(cf, CV_32FC3);
    cv::Mat cov3;
    cv::merge(std::vector<cv::Mat>{cov, cov, cov}, cov3);
    mf = mf.mul(cv::Scalar(1, 1, 1) - cov3) + cf.mul(cov3);
    mf.convertTo(m, CV_8UC3);
    return m;
}

static void run(bool video, const char *what)
{
    std::vector<cv::Mat> frames;
    for (int i = 0; i < (video ? 60 : 8); ++i) frames.push_back(scene(i, video));
    const ScreenResult r = findScreen(frames);
    std::printf("%s: ok=%d method=%s confidence=%.2f %s\n", what, r.ok, r.method.c_str(), r.confidence, r.reason.c_str());
    CHECK(r.ok);
    for (int k = 0; k < 4; ++k) {
        std::printf("  corner %c: (%.2f, %.2f) expected (%.2f, %.2f)\n", "ABCD"[k], r.cam[k].x, r.cam[k].y, CV640[k].x, CV640[k].y);
        // full-resolution sub-pixel refinement: ±1 px (versus ±6 before, on 240×180)
        CHECK(std::hypot(r.cam[k].x - CV640[k].x, r.cam[k].y - CV640[k].y) <= 0.5f);
    }
}

// 1280×720 camera (16:9 band): analysis with the right aspect and at full resolution
static void runHd(bool video, const char *what)
{
    const cv::Point2f C[4] = {{156.3f, 524.6f}, {346.2f, 226.1f}, {950.7f, 122.4f}, {1240.5f, 436.2f}};
    const cv::Mat cov = coverage(1280, 720, C);
    std::vector<cv::Mat> frames;
    for (int i = 0; i < (video ? 60 : 8); ++i) {
        cv::Mat m(720, 1280, CV_8UC1, cv::Scalar(20));
        cv::randn(m, cv::Scalar(22), cv::Scalar(4));
        cv::Mat content(720, 1280, CV_8UC1, cv::Scalar(video ? (i * 37) % 200 + 30 : 235));
        if (video) cv::rectangle(content, cv::Rect((i * 57) % 1000, (i * 31) % 500, 360, 260), cv::Scalar(240), -1);
        cv::Mat mf, cf;
        m.convertTo(mf, CV_32F);
        content.convertTo(cf, CV_32F);
        mf = mf.mul(1 - cov) + cf.mul(cov);
        mf.convertTo(m, CV_8U);
        frames.push_back(m);
    }
    ScreenStats st;
    for (const cv::Mat &f : frames) st.add(f);
    const ScreenResult r = findScreen(st);
    std::printf("%s: ok=%d method=%s confidence=%.2f %s\n", what, r.ok, r.method.c_str(), r.confidence, r.reason.c_str());
    CHECK(r.ok);
    CHECK(r.camW == 1280 && r.camH == 720);
    for (int k = 0; k < 4; ++k) {
        float best = 1e9f;
        for (const cv::Point2f &t : C) best = std::min(best, std::hypot(r.cam[k].x - t.x, r.cam[k].y - t.y));
        std::printf("  corner %c: (%.2f, %.2f) deviation %.2f px\n", "ABCD"[k], r.cam[k].x, r.cam[k].y, best);
        CHECK(best <= 0.5f);
    }
}

int main()
{
    for (int i = 0; i < 4; ++i) CV640[i] = cv::Point2f(CORNERS[i].x + 0.5f, CORNERS[i].y + 0.5f); // pixel centres
    run(true, "video");
    run(false, "white screen");
    // White screen: ONE picture is enough (no need to accumulate), 3 to be robust to noise
    for (int nimg : {1, 3}) {
        std::vector<cv::Mat> few;
        for (int i = 0; i < nimg; ++i) few.push_back(scene(i, false));
        const ScreenResult r = findScreen(few);
        std::printf("white screen, %d picture(s): ok=%d %s\n", nimg, r.ok, r.method.c_str());
        CHECK(r.ok);
        for (int k = 0; k < 4; ++k) {
            std::printf("  corner %c: deviation %.2f px\n", "ABCD"[k], std::hypot(r.cam[k].x - CV640[k].x, r.cam[k].y - CV640[k].y));
            CHECK(std::hypot(r.cam[k].x - CV640[k].x, r.cam[k].y - CV640[k].y) <= 0.5f);
        }
    }
    runHd(true, "720p video");
    runHd(false, "720p white screen");
    // Screen off: clear failure
    std::vector<cv::Mat> dark(8, cv::Mat(480, 640, CV_8UC3, cv::Scalar(15, 15, 15)));
    CHECK(!findScreen(dark).ok);
    // Degenerate cases: no picture, empty pictures, grey levels, fully lit room
    CHECK(!findScreen(std::vector<cv::Mat>()).ok);
    CHECK(!findScreen(std::vector<cv::Mat>(3, cv::Mat())).ok);
    {
        std::vector<cv::Mat> gray;
        for (int i = 0; i < 8; ++i) {
            cv::Mat g;
            cv::cvtColor(scene(i, false), g, cv::COLOR_BGR2GRAY);
            gray.push_back(g);
        }
        gray.push_back(cv::Mat()); // a failed picture in the middle
        const ScreenResult r = findScreen(gray);
        CHECK(r.ok);
        CHECK(std::abs(r.corners[0].x - CORNERS[0].x) <= 6);
    }
    {
        std::vector<cv::Mat> lit;
        for (int i = 0; i < 8; ++i) {
            // Room bright everywhere, black screen in the middle: the bright area touches all 4 borders
            cv::Mat m(480, 640, CV_8UC3, cv::Scalar(230, 230, 230));
            cv::rectangle(m, cv::Rect(200, 150, 240, 180), cv::Scalar(20, 20, 20), -1);
            lit.push_back(m);
        }
        CHECK(!findScreen(lit).ok);
    }
    {
        std::vector<cv::Mat> odd(4, cv::Mat(480, 640, CV_16UC1, cv::Scalar(1000)));
        CHECK(!findScreen(odd).ok); // unexpected format: refused, no exception
    }
    return report("screen");
}
