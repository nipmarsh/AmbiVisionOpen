// Distortion model (lens.h) against public/lens.js: reference values (node, public/lens.js).
#include "../src/lens.h"
#include "check.h"
#include <cmath>

static bool near(double a, double b) { return std::fabs(a - b) < 1e-6; }

int main()
{
    // {k, cx, cy, x, y, distort.x, distort.y, undistort.x, undistort.y} — division model, free optical centre
    const double G[][9] = {
        {-0.18, 320, 240, 600, 430, 571.013589076352, 410.330649730382, 641.400387402253, 458.093120022957},
        {-0.18, 320, 240, 320, 240, 320, 240, 320, 240},
        {-0.18, 320, 240, 500, 100, 490.546963322931, 107.352361859942, 511.184280403611, 91.3011152416357},
        {-0.815, 337.6, 255.7, 330, 185, 330.186263134858, 186.732737320323, 329.799085309073, 183.130964651504},
        {-0.815, 337.6, 255.7, 600, 130, 535.584988634171, 160.857343478219, 798.928234189788, 34.7054914723461},
        {-0.815, 337.6, 255.7, 60, 300, 125.334015912931, 289.573858411589, -127.025662766747, 329.84595410867},
        {0.1, 320, 240, 12, 7, -23.7677433216441, -20.0580655647503, 38.2636396015671, 26.8682728154713},
        {0.1, 330, 250, 600, 430, 620.581694543406, 443.721129695604, 583.327860200551, 418.885240133701},
        {-0.4, 300, 230, 500, 100, 477.572795507725, 114.577682919979, 533.168172544448, 78.440687846109},
    };
    for (const auto &g : G) {
        const lens::Lens L(g[0], g[1], g[2]);
        double x, y;
        lens::distort(L, 640, 480, g[3], g[4], x, y);
        CHECK(near(x, g[5]) && near(y, g[6]));
        lens::undistort(L, 640, 480, g[3], g[4], x, y);
        CHECK(near(x, g[7]) && near(y, g[8]));
        // aller-retour
        double rx, ry;
        lens::distort(L, 640, 480, x, y, rx, ry);
        CHECK(std::fabs(rx - g[3]) < 1e-6 && std::fabs(ry - g[4]) < 1e-6);
    }
    double x, y;
    lens::undistort(0, 640, 480, 12, 34, x, y);
    CHECK(x == 12 && y == 34);
    CHECK(near(lens::kFromMilli(-123), -0.123));
    CHECK(near(lens::kFromMilli(-1900), -1.0));
    CHECK(near(lens::kFromMilli(900), 0.3));
    const lens::Lens c = lens::fromConfig(-815, 3376, 2557);
    CHECK(near(c.k, -0.815) && near(c.cx, 337.6) && near(c.cy, 255.7));
    return report("lens");
}
