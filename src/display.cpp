#include <stdarg.h>
#include <stdint.h>
#include <stddef.h>

#include "hardware.h"

#if !defined(USE_OWN_DISPLAY) && !defined(USE_HOST_DISPLAY)

#include "machine.h"
#include "debugging.h"
#include "memory.h"
#include "display.h"

#if defined(USE_ESPI)
#pragma message "Configure TFT_eSPI in Makefile or <TFT_eSPI/User_Setup.h>"
#include <TFT_eSPI.h>

static TFT_eSPI tft;
Display::Display(): Adafruit_GFX(tft.width(), tft.height()) {
	tft.init();
}

#elif defined(USE_VGA)
#pragma message ("Bitluni VGA configured: " STR(VGA_RESOLUTION) )
#include <ESP32Video.h>

#if VGA_BIT_DEPTH == 6
static VGA6Bit vga;
#elif VGA_BIT_DEPTH == 3 && defined(VGA_3BIT_PACKED)
// two pixels per byte, unpacked by the line interrupt: half the frame buffer
// of VGA3Bit, for boards without PSRAM
static VGA3BitI vga;
#elif VGA_BIT_DEPTH == 3
static VGA3Bit vga;
#elif VGA_BIT_DEPTH == 1
static VGA1BitI vga;
#else
#pragma error "VGA_BIT_DEPTH not defined!"
#endif
Display::Display(): Adafruit_GFX(VGA_RESOLUTION.hRes, VGA_RESOLUTION.vRes / VGA_RESOLUTION.vDiv) {}

static uint8_t toVGAColour(uint16_t c) {
    // 1. Extract 5-bit Red, 6-bit Green, 5-bit Blue
    uint8_t r = (c >> 11) & 0x1F;
    uint8_t g = (c >> 5) & 0x3F;
    uint8_t b = c & 0x1F;

    // 2. Convert to 8-bit and let bitluni handle the final mapping
    // We use (val << 3) | (val >> 2) for accurate 5-to-8 bit scaling
    return vga.RGB(
        (r << 3) | (r >> 2),
        (g << 2) | (g >> 4),
        (b << 3) | (b >> 2));
}

#elif defined(USE_DVI)
#pragma message ("PicoDVI configured: " STR(DVI_RESOLUTION) " config: " STR(DVI_CONFIG))
#include <PicoDVI.h>

#if DVI_BIT_DEPTH == 8
static DVIGFX8 dvi(DVI_RESOLUTION, DVI_DOUBLE_BUFFERED, DVI_CONFIG);

#if !defined(DVI_MAX_PALETTE_SIZE)
#define DVI_MAX_PALETTE_SIZE	16
#endif

static uint16_t colours[DVI_MAX_PALETTE_SIZE] = { BLACK, WHITE };
static uint16_t nextcol = 2;

#elif DVI_BIT_DEPTH == 0
static DVItext1 dvi(DVI_RESOLUTION, DVI_CONFIG);

#elif DVI_BIT_DEPTH == 1
static DVIGFX1 dvi(DVI_RESOLUTION, DVI_DOUBLE_BUFFERED, DVI_CONFIG);

#elif DVI_BIT_DEPTH == 16
static DVIGFX16 dvi(DVI_RESOLUTION, DVI_CONFIG);
#endif
Display::Display(): Adafruit_GFX(0, 0) {}

inline int toColourIndex(uint16_t c) {
#if DVI_BIT_DEPTH == 8
	for (int i = 0; i < nextcol; i++)
		if (c == colours[i])
			return i;
	if (nextcol < DVI_MAX_PALETTE_SIZE) {
		colours[nextcol] = c;
		dvi.setColor(nextcol, c);
		return nextcol++;
	}
	return 1;	// WHITE
#elif DVI_BIT_DEPTH == 1 || DVI_BIT_DEPTH == 0
	return c != 0;
#elif DVI_BIT_DEPTH == 16
	return c;
#else
#pragma error "Display not configured!"
#endif
}

#else
#pragma error "Display not configured!"
#endif

inline void Display::rotate(int16_t &x, int16_t &y) {
#if defined(USE_VGA)
	if (rotation == 0) return;

	int16_t tx = x, ty = y;

	if (rotation == 1) { // 90°
		tx = (WIDTH - 1) - y;
		ty = x;
	} else if (rotation == 2) { // 180°
		tx = (WIDTH - 1) - x;
		ty = (HEIGHT - 1) - y;
	} else if (rotation == 3) { // 270°
		tx = y;
		ty = (HEIGHT - 1) - x;
	}
	x = tx;
	y = ty;
#endif
}

void Display::drawPixel(int16_t x, int16_t y, uint16_t col) {

#if defined(USE_VGA)
	rotate(x, y);
#endif

	x += _sox;
	y += _soy;

	if (x < 0 || y < 0 || x >= _width || y >= _height) return;

#if defined(USE_ESPI)
	tft.drawPixel(x, y, col);
#elif defined(USE_VGA)
	vga.dot(x, y, toVGAColour(col));
#elif defined(USE_DVI)
	dvi.drawPixel(x, y, toColourIndex(col));
#endif
}

void Display::drawFastHLine(int16_t x, int16_t y, int16_t w, uint16_t col) {

	x += _sox;
	y += _soy;

#if defined(USE_ESPI)
	tft.drawFastHLine(x, y, w, col);
#elif defined(USE_DVI)
	dvi.drawFastHLine(x, y, w, toColourIndex(col));
#elif defined(USE_VGA)
	if (rotation == 0)
		vga.line(x, y, x+w-1, y, toVGAColour(col));
	else
		Adafruit_GFX::drawFastHLine(x, y, w, col);
#endif
}

void Display::drawFastVLine(int16_t x, int16_t y, int16_t h, uint16_t col) {

	x += _sox;
	y += _soy;

#if defined(USE_ESPI)
	tft.drawFastVLine(x, y, h, col);
#elif defined(USE_DVI)
	dvi.drawFastVLine(x, y, h, toColourIndex(col));
#elif defined(USE_VGA)
	if (rotation == 0)
		vga.line(x, y, x, y+h-1, toVGAColour(col));
	else
		Adafruit_GFX::drawFastVLine(x, y, h, col);
#endif
}

void Display::fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t col) {

#if defined(USE_ESPI)
	tft.fillRect(x + _sox, y + _soy, w, h, col);
#elif defined(USE_DVI)
	dvi.fillRect(x + _sox, y + _soy, w, h, toColourIndex(col));
#elif defined(USE_VGA)
	if (rotation == 0)
		vga.fillRect(x + _sox, y + _soy, w, h, toVGAColour(col));
	else
		Adafruit_GFX::fillRect(x, y, w, h, col);
#endif
}

void Display::setScreen(uint16_t swidth, uint16_t sheight, uint8_t centering) {

	DBG_DSP("setScreen: %u,%u (%u)", swidth, sheight, centering);

	int16_t dwidth = _width, dheight = _height;

	_sw = dwidth;
	_sh = dheight;
	_sox = _soy = 0;

#if defined(USE_VGA)
	if (rotation & 1) {
		uint16_t t = dwidth;
		dwidth = dheight;
		dheight = t;
	}
#endif

	if (swidth < dwidth && (centering & CENTER_SCREEN_X)) {
		_sox = (dwidth - swidth) / 2;
		_sw = dwidth - _sox;
	}

	if (swidth >= dwidth && (centering & CENTER_DISPLAY_X))
		_sox = -(int16_t)(swidth - dwidth) / 2;

	if (sheight < dheight && (centering & CENTER_SCREEN_Y)) {
		_soy = (dheight - sheight - charHeight()) / 2;
		_sh = dheight - _soy;
	}

	if (sheight >= dheight && (centering & CENTER_DISPLAY_Y))
		_soy = -(int16_t)(sheight - dheight) / 2;

	DBG_DSP("setScreen: %d,%d %u,%u", _sox, _soy, _sw, _sh);
}

uint16_t Display::charHeight() {

	if (_ch == 0)
		_ch = gfxFont? gfxFont->yAdvance: 8 * textsize_y;
	return _ch;
}

uint16_t Display::charWidth() {

	if (_cw == 0) {

		int16_t x1, y1;
		uint16_t h;

		// We use "0" as a standard width reference for monospace-style grids
		getTextBounds("0", 0, 0, &x1, &y1, &_cw, &h);
	}
	return _cw;
}

#if !defined(DISPLAY_DEFAULT_FONT)
#define DISPLAY_DEFAULT_FONT	0
#endif

#if !defined(DISPLAY_TEXT_SIZE_Y)
#define DISPLAY_TEXT_SIZE_Y	1
#endif

bool Display::begin(uint16_t bg, uint16_t fg, orientation_t orient) {

	bool ok = true;
	_sox = _soy = 0;
	_cw = _ch = 0;

#if defined(USE_ESPI)
	DBG_DSP("ESPI");

#elif defined(USE_DVI)
	static bool init;
	if (!init) {
		ok = dvi.begin();
		_width = WIDTH = dvi.width();
		_height = HEIGHT = dvi.height();
		init = true;
	}
	#if DVI_BIT_DEPTH == 8
	for (int i = 0; i < nextcol; i++)
		dvi.setColor(i, colours[i]);
	#endif
	DBG_DSP("DVI: %s %d %s: %s", STR(DVI_RESOLUTION), DVI_BIT_DEPTH, STR(DVI_CONFIG), success(ok));

#elif defined(USE_VGA)
	static bool init = false;
	if (!init) {
		#if VGA_BIT_DEPTH == 6
		Mode mode = VGA_RESOLUTION;
		ok = vga.init(mode, R0_PIN, R1_PIN, G0_PIN, G1_PIN, B0_PIN, B1_PIN, HSYNC_PIN, VSYNC_PIN);
		#elif VGA_BIT_DEPTH == 3 || VGA_BIT_DEPTH == 1
		ok = vga.init(VGA_RESOLUTION, R0_PIN, G0_PIN, B0_PIN, HSYNC_PIN, VSYNC_PIN);
		#else
		#pragma error "Unsupported bit-depth!"
		#endif
		init = true;
		DBG_DSP("VGA: mode: %s bit-depth: %d: %s", STR(VGA_RESOLUTION), VGA_BIT_DEPTH, success(ok));
	}

#else
	DBG_DSP("display???");
	ok = false;
#endif
	setFont((const GFXfont *)DISPLAY_DEFAULT_FONT);
	setRotation(orient);
	setTextColor(fg, bg);
	setTextSize(1, DISPLAY_TEXT_SIZE_Y);
	_oxstat = _width;
	DBG_INI("display: %dx%d: %s", _width, _height, success(ok));
	return ok;
}

void Display::fillScreen(uint16_t col) {
#if defined(USE_ESPI)
	tft.fillScreen(col);
#elif defined(USE_VGA)
	vga.clear(toVGAColour(col));
#elif defined(USE_DVI)
	dvi.fillScreen(toColourIndex(col));
#endif
}

void Display::setRotation(uint8_t r) {
	Adafruit_GFX::setRotation(r);
#if defined(USE_ESPI)
	tft.setRotation(r);
#elif defined(USE_DVI)
	dvi.setRotation(r);
#elif defined(USE_VGA)
	// Bitluni doesn't know about rotation: handle that explicitly in drawPixel()
#endif
}

void Display::status(const char *s) {

	int16_t x, y, x1, y1;
	uint16_t w, h;
	getTextBounds(s, 0, 0, &x1, &y1, &w, &h);

	x = _sw - w - _sox;
	y = _sh - h - _soy;
	fillRect(min(x, _oxstat), y, _width, h, textbgcolor);

	setCursor(x - x1, y - y1);
	print(s);
	_oxstat = x;
}

void Display::statusf(const char *fmt, ...) {
	va_list args;
	char buf[80];
	va_start(args, fmt);
	vsnprintf(buf, sizeof(buf), fmt, args);
	va_end(args);
	status(buf);
}
#else
#pragma message "OWN display configured"
#endif
