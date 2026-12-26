#include <SPI.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include <Adafruit_Sensor.h>
#include <Adafruit_MPU6050.h>

#define TFT_CS    4
#define TFT_DC    3
#define TFT_RST   2
#define I2C_SDA   5
#define I2C_SCL   6
Adafruit_ILI9341 tft = Adafruit_ILI9341(TFT_CS, TFT_DC, 9, 7, TFT_RST, 8);  // cs, dc, mosi, sclk, rst, miso

// ---------------- Maze images ----------------
#include "maze_main.h"
#if defined(__has_include)
  #if __has_include("maze_orthogonal.h")
    #include "maze_orthogonal.h"
    #define HAS_MAZE2 1
  #endif
#endif

#define MAZE_W 320
#define MAZE_H 240

struct Level {
  const uint16_t *img;
  uint8_t wallR, wallG, wallB;
  uint8_t tolR, tolG, tolB;
  uint16_t ballColor;
};

const Level levels[] = {
  { maze_main, 4, 0, 31,   31, 31, 19,   ILI9341_RED },
#ifdef HAS_MAZE2
  { img_20_by_15_orthogonal_maze, 29, 0, 31,   0, 1, 0,   ILI9341_BLACK },
#endif
};
const int NUM_LEVELS = sizeof(levels) / sizeof(levels[0]);

// ---------------- Settings ----------------
#define MPU_ADDR         0x68
#define BALL_R           3
#define SPEED            2
#define TILT_THRESHOLD   2.0
#define SHAKE_THRESHOLD  18.0
#define SHAKE_TO_MENU    0

// Flip these if the ball moves the wrong way for how your MPU6050 is mounted
#define SWAP_XY          0
#define INVERT_X         0
#define INVERT_Y         1

#define START_Y          8

Adafruit_MPU6050 mpu;
int curLevel = 0;
int ballX, ballY;
int startX, goalX0, goalX1, goalY;

// ---------------- MPU6050 ----------------
void readTilt(float &x, float &y, float &mag) {
  sensors_event_t a, g, temp;
  mpu.getEvent(&a, &g, &temp);
  x = a.acceleration.x;
  y = a.acceleration.y;
  mag = sqrtf(x * x + y * y + a.acceleration.z * a.acceleration.z);
  if (SWAP_XY)  { float t = x; x = y; y = t; }
  if (INVERT_X) x = -x;
  if (INVERT_Y) y = -y;
}

// ---------------- Walls ----------------
bool isWall(int x, int y) {
  if (x < 0 || x >= MAZE_W || y < 0) return true;  // screen edges
  if (y >= MAZE_H) return false;                    // below screen = exit
  const Level &L = levels[curLevel];
  uint16_t c = pgm_read_word(&L.img[y * MAZE_W + x]);
  int r = c >> 11, g = (c >> 5) & 0x3F, b = c & 0x1F;
  return abs(r - L.wallR) <= L.tolR && abs(g - L.wallG) <= L.tolG && abs(b - L.wallB) <= L.tolB;
}

bool hitsWall(int cx, int cy) {
  for (int dy = -BALL_R; dy <= BALL_R; dy++)
    for (int dx = -BALL_R; dx <= BALL_R; dx++)
      if (dx * dx + dy * dy <= BALL_R * BALL_R && isWall(cx + dx, cy + dy))
        return true;
  return false;
}

bool findGap(int y, int &gx0, int &gx1) {
  int runStart = -1;
  for (int x = 1; x <= MAZE_W - 1; x++) {
    bool open = (x < MAZE_W - 1) && !isWall(x, y);
    if (open && runStart < 0) runStart = x;
    if (!open && runStart >= 0) {
      if (x - runStart >= 10) { gx0 = runStart; gx1 = x - 1; return true; }
      runStart = -1;
    }
  }
  return false;
}

// ---------------- Drawing ----------------
void eraseBall(int cx, int cy) {
  static uint16_t buf[(2 * BALL_R + 1) * (2 * BALL_R + 1)];
  const uint16_t *img = levels[curLevel].img;
  int x0 = max(cx - BALL_R, 0), x1 = min(cx + BALL_R, MAZE_W - 1);
  int y0 = max(cy - BALL_R, 0), y1 = min(cy + BALL_R, MAZE_H - 1);
  int w = x1 - x0 + 1, h = y1 - y0 + 1;
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++)
      buf[y * w + x] = pgm_read_word(&img[(y0 + y) * MAZE_W + x0 + x]);
  tft.drawRGBBitmap(x0, y0, buf, w, h);
}

void startLevel(int index) {
  curLevel = index;
  tft.drawRGBBitmap(0, 0, levels[curLevel].img, MAZE_W, MAZE_H);

  int t0, t1;
  if (findGap(0, t0, t1)) startX = (t0 + t1) / 2; else startX = 152;
  if (!findGap(MAZE_H - 1, goalX0, goalX1)) { goalX0 = 160; goalX1 = 173; }
  goalY = MAZE_H - 5;
  Serial.printf("Level %d: start x=%d, exit x=%d..%d\n", index + 1, startX, goalX0, goalX1);

  ballX = startX;
  ballY = START_Y;
  tft.fillCircle(ballX, ballY, BALL_R, levels[curLevel].ballColor);
}

void showYouWin() {
  tft.fillRect(104, 106, 112, 28, ILI9341_BLACK);
  tft.drawRect(104, 106, 112, 28, ILI9341_GREEN);
  tft.setTextSize(2);
  tft.setTextColor(ILI9341_GREEN);
  tft.setCursor(112, 113);
  tft.print("YOU WIN!");
  delay(3000);
}

// ---------------- Menu ----------------
const int THUMB_W = 128, THUMB_H = 96, THUMB_Y = 70;

int thumbX(int i) {
  int gap = (MAZE_W - NUM_LEVELS * THUMB_W) / (NUM_LEVELS + 1);
  return gap + i * (THUMB_W + gap);
}

void drawThumbnails() {
  static uint16_t row[THUMB_W];
  for (int i = 0; i < NUM_LEVELS; i++) {
    const uint16_t *img = levels[i].img;
    for (int ty = 0; ty < THUMB_H; ty++) {
      int sy = ty * MAZE_H / THUMB_H;
      for (int tx = 0; tx < THUMB_W; tx++)
        row[tx] = pgm_read_word(&img[sy * MAZE_W + tx * MAZE_W / THUMB_W]);
      tft.drawRGBBitmap(thumbX(i), THUMB_Y + ty, row, THUMB_W, 1);
    }
  }
}

void drawMenuSelection(int sel) {
  for (int i = 0; i < NUM_LEVELS; i++) {
    uint16_t col = (i == sel) ? ILI9341_YELLOW : ILI9341_DARKGREY;
    int x = thumbX(i) - 4, y = THUMB_Y - 4;
    tft.drawRect(x, y, THUMB_W + 8, THUMB_H + 8, col);
    tft.drawRect(x + 1, y + 1, THUMB_W + 6, THUMB_H + 6, col);
    tft.drawRect(x + 2, y + 2, THUMB_W + 4, THUMB_H + 4, col);
    tft.setTextSize(2);
    tft.setTextColor(col, ILI9341_BLACK);
    tft.setCursor(thumbX(i) + THUMB_W / 2 - 24, THUMB_Y + THUMB_H + 14);
    tft.print("Maze ");
    tft.print(i + 1);
  }
}

// Tilt left/right to choose, shake to confirm. Returns the chosen level index.
int showMenu() {
  tft.fillScreen(ILI9341_BLACK);
  tft.setTextSize(2);
  tft.setTextColor(ILI9341_WHITE);
  tft.setCursor(88, 16);
  tft.print("SELECT MAZE");
  tft.setTextSize(1);
  tft.setTextColor(ILI9341_CYAN);
  tft.setCursor(70, 208);
  tft.print("Tilt = choose     Shake = start");
  drawThumbnails();

  int sel = 0;
  bool armed = false;
  drawMenuSelection(sel);
  delay(500); // time to let board boot

  while (true) {
    float tx, ty, mag;
    readTilt(tx, ty, mag);

    if (mag > SHAKE_THRESHOLD) {
      delay(600);
      return sel;
    }
    if (armed && tx > TILT_THRESHOLD)       { sel = (sel + 1) % NUM_LEVELS; drawMenuSelection(sel); armed = false; }
    else if (armed && tx < -TILT_THRESHOLD) { sel = (sel + NUM_LEVELS - 1) % NUM_LEVELS; drawMenuSelection(sel); armed = false; }
    else if (fabsf(tx) < TILT_THRESHOLD / 2) armed = true;

    delay(20);
  }
}

// ---------------- Main ----------------
void setup() {
  Serial.begin(115200);

  Wire.begin(I2C_SDA, I2C_SCL);
  if (!mpu.begin(MPU_ADDR, &Wire)) {
    Serial.println("MPU6050 not found - check wiring");
    while (1) delay(10);
  }
  mpu.setAccelerometerRange(MPU6050_RANGE_8_G);
  mpu.setFilterBandwidth(MPU6050_BAND_44_HZ);

  tft.begin();
  tft.setRotation(1);

  int first = (NUM_LEVELS > 1) ? showMenu() : 0;
  startLevel(first);
}

void loop() {
  float tx, ty, mag;
  readTilt(tx, ty, mag);

#if SHAKE_TO_MENU
  if (mag > SHAKE_THRESHOLD && NUM_LEVELS > 1) {
    startLevel(showMenu());
    return;
  }
#endif

  int dx = 0, dy = 0;
  if (tx >  TILT_THRESHOLD) dx =  SPEED;
  if (tx < -TILT_THRESHOLD) dx = -SPEED;
  if (ty >  TILT_THRESHOLD) dy =  SPEED;
  if (ty < -TILT_THRESHOLD) dy = -SPEED;

  int newX = ballX, newY = ballY;
  if (dx != 0 && !hitsWall(ballX + dx, ballY)) newX = ballX + dx;
  if (dy != 0 && !hitsWall(newX, ballY + dy))  newY = ballY + dy;

  if (newX != ballX || newY != ballY) {
    eraseBall(ballX, ballY);
    ballX = newX;
    ballY = newY;
    tft.fillCircle(ballX, ballY, BALL_R, levels[curLevel].ballColor);
  }

  if (ballY >= goalY && ballX >= goalX0 && ballX <= goalX1) {
    showYouWin();
    startLevel((curLevel + 1) % NUM_LEVELS);
  }

  delay(10);
}
