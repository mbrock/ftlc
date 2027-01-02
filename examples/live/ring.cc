// MIT License, see LICENSE
// The spinning ring from filnix.org/ftlc, in C++.
#include <live/host.hh>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>

double radius(double u);

void draw(int frame) {
    constexpr int width = 78, height = 32;
    double depth[height][width];
    char screen[height][width + 1];
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            screen[y][x] = ' ';
            depth[y][x] = -100;
        }
        screen[y][width] = 0;
    }
    double b = frame * .015;
    double a = .72 * sin(1.5*b);
    double sa = sin(a), ca = cos(a), sb = sin(b), cb = cos(b);
    for (double u = 0; u < 6.284; u += .028) {
        double cu = cos(u), su = sin(u), r = radius(u);
        for (double v = 0; v < 6.284; v += .045) {
            double cv = cos(v), sv = sin(v);
            double nx = cv*cu, ny = cv*su*ca - sv*sa, nz = cv*su*sa + sv*ca;
            double x = r*cu + .52*nx, y = r*su*ca + .52*ny, z = r*su*sa + .52*nz;
            int col = int(39 + (x*cb - y*sb)*13);
            int row = int(16 + (y*cb + x*sb)*5.65);
            if (col < 0 || col >= width || row < 0 || row >= height || z <= depth[row][col]) continue;
            depth[row][col] = z;
            double light = .38*(ny*sb - nx*cb) - .62*(ny*cb + nx*sb) + .68*nz;
            screen[row][col] = ".,:;=+*#%@"[int((1 + light)*4.95)];
        }
    }
    printf("\033[Hframe %d\n", frame);
    for (int y = 0; y < height; ++y) puts(screen[y]);
    fflush(stdout);
}

// Try saving: return 1.7 + .55 * cos(3*u);
double radius(double u) {
    return 1.9;
}

int main(int argc, char**) {
    // With an argument, read one byte per frame for a reproducible capture.
    if (argc == 1) printf("\033[2J");
    for (int frame = 0; argc == 1 || getchar() != EOF; ++frame) {
        ftl::live::poll();
        draw(frame);
        if (argc == 1) std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
}
