// Reference: straightforward LedMapper implementation (before optimisation), kept for the equivalence
// tests and the bench: full-frame BGR picture -> warpPerspective 320×180 -> resize(INTER_AREA) per band;
// statistics on the straightened picture and on the full-frame grey.
#pragma once
#include "../src/bars.h"
#include "../src/model.h"
#include <algorithm>
#include <cmath>
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <vector>

struct OldStats {
    float screenMean = 0, ambientMean = 0, peak = 0;
    cv::Vec3f average;
};

class ReferenceLedMapper {
public:
    static const int W = 320, H = 180;
    static std::vector<cv::Point2f> screenCorners(const DeviceConfig &c)
    {
        const cv::Point2f img[4] = {cv::Point2f(c.screenTrackA.x, c.screenTrackA.y), cv::Point2f(c.screenTrackB.x, c.screenTrackB.y),
                                    cv::Point2f(c.screenTrackC.x, c.screenTrackC.y), cv::Point2f(c.screenTrackD.x, c.screenTrackD.y)};
        const int rot = std::max(0, std::min(3, c.tvOrientation - 1));
        std::vector<cv::Point2f> real(4);
        for (int i = 0; i < 4; ++i) real[i] = img[(i + rot) % 4];
        return real;
    }
    void configure(const DeviceConfig &c, int camWidth = 640, int camHeight = 480)
    {
        left_ = std::max(0, c.cLeftLED);
        top_ = std::max(0, c.cTopLED);
        right_ = std::max(0, c.cRightLED);
        bottom_ = std::max(0, c.cBottomLED);
        blackBars_ = c.blackBars;
        const float so = c.aSidesOffset / 100.f, sw = c.aSidesWidth / 100.f;
        const float to = c.aTopBottomOffset / 100.f, tw = c.aTopBottomWidth / 100.f;
        if (sw >= 0.05f && tw >= 0.05f && so + sw <= 0.6f && to + tw <= 0.6f) {
            sOff_ = so; sW_ = sw; tOff_ = to; tW_ = tw;
        } else {
            sOff_ = tOff_ = 0.02f;
            sW_ = tW_ = 0.23f;
        }
        std::vector<cv::Point2f> src = screenCorners(c);
        const double area = std::fabs(cv::contourArea(src));
        if (area < 400)
            src = {cv::Point2f(0, float(camHeight)), cv::Point2f(0, 0), cv::Point2f(float(camWidth), 0),
                   cv::Point2f(float(camWidth), float(camHeight))};
        const std::vector<cv::Point2f> dst = {cv::Point2f(0, H), cv::Point2f(0, 0), cv::Point2f(W, 0), cv::Point2f(W, H)};
        homography_ = cv::getPerspectiveTransform(src, dst);
        ambientMask_ = cv::Mat(camHeight, camWidth, CV_8UC1, cv::Scalar(255));
        std::vector<cv::Point> quad;
        for (const cv::Point2f &p : src) quad.push_back(cv::Point(int(p.x), int(p.y)));
        cv::fillConvexPoly(ambientMask_, quad, cv::Scalar(0));
        barTop_ = barBottom_ = barLeft_ = barRight_ = 0;
        tracker_.reset();
    }
    unsigned total() const { return unsigned(left_ + top_ + right_ + bottom_); }
    cv::Vec4f blackBars() const { return cv::Vec4f(barTop_, barBottom_, barLeft_, barRight_); }

    bool map(const cv::Mat &bgr, std::vector<uint8_t> &rgb, OldStats &st)
    {
        rgb.clear();
        if (bgr.empty() || homography_.empty()) return false;
        cv::warpPerspective(bgr, warped_, homography_, cv::Size(W, H), cv::INTER_LINEAR, cv::BORDER_REPLICATE);
        cv::cvtColor(warped_, gray_, cv::COLOR_BGR2GRAY);
        // average colour: central part of the rectified screen only (20..80 %), like LedMapper
        const cv::Scalar avg = cv::mean(warped_(cv::Rect(W / 5, H / 5, W * 4 / 5 - W / 5, H * 4 / 5 - H / 5)));
        st.average = cv::Vec3f(float(avg[2]), float(avg[1]), float(avg[0]));
        st.screenMean = float(cv::mean(gray_)[0]);
        if (ambientMask_.size() == bgr.size()) {
            cv::Mat g;
            cv::cvtColor(bgr, g, cv::COLOR_BGR2GRAY);
            st.ambientMean = float(cv::mean(g, ambientMask_)[0]);
        }
        if (blackBars_) updateBlackBars();
        if (total() == 0) return false;
        const float x0 = barLeft_, y0 = barTop_, w = W - barLeft_ - barRight_, h = H - barTop_ - barBottom_;
        auto R = [](float x, float y, float ww, float hh) { return cv::Rect(int(x), int(y), std::max(1, int(ww + 0.5f)), std::max(1, int(hh + 0.5f))); };
        const cv::Rect leftR = R(x0 + sOff_ * w, y0 + tOff_ * h, sW_ * w, (1 - 2 * tOff_) * h);
        const cv::Rect topR = R(x0 + sOff_ * w, y0 + tOff_ * h, (1 - 2 * sOff_) * w, tW_ * h);
        const cv::Rect rightR = R(x0 + (1 - sOff_ - sW_) * w, y0 + tOff_ * h, sW_ * w, (1 - 2 * tOff_) * h);
        const cv::Rect bottomR = R(x0 + sOff_ * w, y0 + (1 - tOff_ - tW_) * h, (1 - 2 * sOff_) * w, tW_ * h);
        rgb.reserve(total() * 3);
        st.peak = 0;
        sampleBand(leftR, left_, true, true, rgb, st.peak);
        sampleBand(topR, top_, false, false, rgb, st.peak);
        sampleBand(rightR, right_, true, false, rgb, st.peak);
        sampleBand(bottomR, bottom_, false, true, rgb, st.peak);
        return true;
    }

private:
    cv::Mat homography_, ambientMask_, warped_, gray_;
    int left_ = 0, top_ = 0, right_ = 0, bottom_ = 0;
    float sOff_ = 0.02f, sW_ = 0.23f, tOff_ = 0.02f, tW_ = 0.23f;
    bool blackBars_ = true;
    float barTop_ = 0, barBottom_ = 0, barLeft_ = 0, barRight_ = 0;
    bars::Tracker tracker_;

    void updateBlackBars()
    {
        // share of each row/column above black (a logo in a bar does not make it picture)
        cv::Mat lit, rows, cols;
        cv::threshold(gray_, lit, 12, 1, cv::THRESH_BINARY);
        lit.convertTo(lit, CV_32F);
        // a tenth at each end of a line left out (wall near the corners, channel logos)
        cv::reduce(lit.colRange(W / 10, W - W / 10), rows, 1, cv::REDUCE_AVG, CV_32F);
        cv::Mat grayF, rowMean, colMean;
        gray_.convertTo(grayF, CV_32F);
        cv::reduce(grayF.colRange(W / 10, W - W / 10), rowMean, 1, cv::REDUCE_AVG, CV_32F);
        // columns: only the rows between the top and bottom bars applied (point k at row 6k + 2.5)
        {
            int k0 = std::min(H / 6, (int(std::lround(barTop_)) + 3) / 6);
            int k1 = std::max(k0, std::min(H / 6, (H - int(std::lround(barBottom_)) - 3 + 5) / 6));
            { const int cut = (k1 - k0) / 10; k0 += cut; k1 -= cut; }
            cv::Mat in(0, W, lit.type()), inG(0, W, grayF.type());
            for (int k = k0; k < k1; ++k) { in.push_back(lit.row(std::min(H - 1, k * 6 + 2))); inG.push_back(grayF.row(std::min(H - 1, k * 6 + 2))); }
            if (in.rows) { cv::reduce(in, cols, 0, cv::REDUCE_AVG, CV_32F); cv::reduce(inG, colMean, 0, cv::REDUCE_AVG, CV_32F); }
            else { cols = cv::Mat::zeros(1, W, CV_32F); colMean = cv::Mat::zeros(1, W, CV_32F); }
        }
        const float black = 0.25f; // share of the points
        auto scan = [&](const cv::Mat &v, const cv::Mat &mean, int n, bool fromEnd) {
            const int lim = n / 4;
            auto picture = [&](int i) {
                const float m = v.at<float>(fromEnd ? n - 1 - i : i), g = mean.at<float>(fromEnd ? n - 1 - i : i);
                return m >= black && g > 12.f;
            };
            // the first of bars::RUN picture lines in a row (a run cut by lim counts)
            for (int i = 0; i < lim; ++i) {
                bool all = true;
                for (int j = i; j < i + bars::RUN && all; ++j) all = j >= lim || picture(j);
                if (all) return float(i);
            }
            return float(lim);
        };
        const float t = scan(rows, rowMean, H, false), b = scan(rows, rowMean, H, true);
        const float l = scan(cols, colMean, W, false), r = scan(cols, colMean, W, true);
        if (t >= H / 4 && b >= H / 4) return;
        const float m[4] = {t, b, l, r};
        auto sharp = [&](const cv::Mat &mean, int n, bool fromEnd, float at) {
            const int lim = n / 4, i = int(at);
            if (i >= lim) return false;
            auto g = [&](int line) { line = std::max(0, std::min(lim - 1, line)); return mean.at<float>(fromEnd ? n - 1 - line : line); };
            return bars::sharpEdge(g(i - bars::EDGE_OUT), g(i + bars::EDGE_IN));
        };
        const bool edge[4] = {sharp(rowMean, H, false, t), sharp(rowMean, H, true, b), sharp(colMean, W, false, l), sharp(colMean, W, true, r)};
        tracker_.update(m, edge);
        barTop_ = tracker_.smooth(0);
        barBottom_ = tracker_.smooth(1);
        barLeft_ = tracker_.smooth(2);
        barRight_ = tracker_.smooth(3);
    }
    void sampleBand(const cv::Rect &rr, int count, bool vertical, bool reverse, std::vector<uint8_t> &out, float &peak)
    {
        if (count <= 0) return;
        cv::Rect r = rr & cv::Rect(0, 0, W, H);
        if (r.width < 1 || r.height < 1) r = cv::Rect(0, 0, 1, 1);
        cv::Mat s;
        cv::resize(warped_(r), s, vertical ? cv::Size(1, count) : cv::Size(count, 1), 0, 0, cv::INTER_AREA);
        for (int i = 0; i < count; ++i) {
            const int k = reverse ? count - 1 - i : i;
            const cv::Vec3b px = vertical ? s.at<cv::Vec3b>(k, 0) : s.at<cv::Vec3b>(0, k);
            out.push_back(px[2]);
            out.push_back(px[1]);
            out.push_back(px[0]);
            peak = std::max(peak, float(std::max(px[0], std::max(px[1], px[2]))));
        }
    }
};
