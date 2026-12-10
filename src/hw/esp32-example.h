#define RAM_SIZE	0x10000u

// TFT display...
#if !defined(USE_OWN_DISPLAY) && !defined(USE_HOST_DISPLAY)
#define USE_ESPI
// must be configured in uC-Makefile, or platformio, or TFT_eSPI's User_Setup.h
//#define USER_SETUP_LOADED
//#define ILI9341_DRIVER
//#define TFT_CS		5
//#define TFT_DC		2
//#define TFT_MOSI	23
//#define TFT_MISO	-1
//#define TFT_SCLK	18
//#define TFT_RST		-1
//#define SPI_FREQUENCY	40000000
//#define LOAD_GLCD
//#define LOAD_GFXFF
#endif

// PS/2 keyboard
#if !defined(USE_OWN_KBD) && !defined(USE_HOST_KBD)
#define USE_PS2_KBD
#endif

#if defined(USE_PS2_KBD)
#define PS2_KBD_DATA	34
#define PS2_KBD_IRQ	35
#endif

// Storage
#if !defined(NO_STORAGE) && !defined(USE_SD) && !defined(USE_LITTLEFS) && !defined(USE_SPIFFS)
#define USE_LITTLEFS
#endif

// sound: dac and pwm
#if !defined(NO_SOUND)
#define DAC_SOUND	25
#define PWM_SOUND	25
#endif
