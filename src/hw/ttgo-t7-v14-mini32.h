// LilyGO TTGO VGA32
// https://www.tinytronics.nl/shop/en/development-boards/microcontroller-boards/with-wi-fi/lilygo-ttgo-vga32-esp32

// Display
#if !defined(USE_OWN_DISPLAY) && !defined(USE_HOST_DISPLAY)

// ESP32Lib by Bitluni, these have been tested:
// -DVGA_RESOLUTION=VGAMode::MODE640x480 -DVGA_BIT_DEPTH=1
// -DVGA_RESOLUTION=VGAMode::MODE400x300 -DVGA_BIT_DEPTH=3
// -DVGA_RESOLUTION=VGAMode::MODE320x240 -DVGA_BIT_DEPTH=6
#define USE_VGA

#if !defined(VGA_BIT_DEPTH)
#define VGA_BIT_DEPTH	6
#endif

#define VGA_640x480	VGAMode::MODE640x480
#define VGA_400x300	VGAMode::MODE400x300
#define VGA_320x240	VGAMode::MODE320x240
#define VGA_552x288	Mode(0, 24, 40, 552, 3, 3, 18, 576, 2, 20800000, 0, 0)

#if !defined(VGA_RESOLUTION)
#define VGA_RESOLUTION	VGA_320x240
#endif

// 6-bit VGA pins
#define R0_PIN	21
#define R1_PIN	22
#define G0_PIN	18
#define G1_PIN	19
#define B0_PIN	4
#define B1_PIN	5
#define HSYNC_PIN	23
#define VSYNC_PIN	15
#endif

// PS/2 Keyboard
#if !defined(USE_OWN_KBD) && !defined(USE_HOST_KBD) && !defined(USE_PS2_KBD)
#define USE_PS2_KBD
#endif

#if defined(USE_PS2_KBD)
#define PS2_KBD_DATA	32
#define PS2_KBD_IRQ	33
#endif

// 64kB RAM
#define RAM_SIZE	0x10000u

// Sound: dac and pwm
#if !defined(NO_SOUND)
#define DAC_SOUND	25
#define PWM_SOUND	25
#endif

// Storage
#if !defined(NO_STORAGE) && !defined(USE_SD) && !defined(USE_LITTLEFS) && !defined(USE_SPIFFS)
#define USE_SPIFFS
#endif

#if defined(USE_SD)
#define SD_SPI	HSPI
#define SD_CS	13
#define SD_MOSI	12
#define SD_CLK	14
#define SD_MISO 2
#endif

// SNES on expansion header.
//
// Note the top silk-screen is incorrect: the rows are printed upside-down. The correct layout is:
// io12 io14 io13 io2
// 3v3  gnd  io39 io34
#if defined(USE_SNES)
#if !defined(SNES_DATA)
#define SNES_DATA	39
#endif
#if !defined(SNES_LATCH)
#define SNES_LATCH	13
#endif
#if !defined(SNES_CLOCK)
#define SNES_CLOCK	14
#endif
#endif
