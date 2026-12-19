#pragma once

#include <serial_dsp.h>
#include <display.h>
#include <debugging.h>

// A character-cell text screen of R rows by C columns on a Display.
// Subclasses supply the look of the cursor: draw_cursor().
template<unsigned R, unsigned C>
class text_dsp: public serial_dsp {
public:
	text_dsp(Display &d, uint16_t fg, uint16_t bg, orientation_t orient):
		display(d), _fg(fg), _bg(bg), _orient(orient) {}

	void write(uint8_t b) override {
		cursor(false);		// display now matches the buffer exactly
		output(b);
		cursor(true);
	}

	void reset() override {
		_cursor = _reverse = false;

		display.begin(_bg, _fg, _orient);
		_rows = display.height() / display.charHeight();
		if (_rows > R) _rows = R;
		_cols = display.width() / display.charWidth();
		if (_cols > C) _cols = C;
		DBG_DSP("screen %ux%u", _cols, _rows);
		display.setScreenChars(_cols, _rows);
		clear();
	}

	void status(const char *s) override { display.status(s); }

	// primitives for a terminal emulation layer such as ansi_dsp
	unsigned rows() const { return _rows; }
	unsigned cols() const { return _cols; }
	unsigned row() const { return _r; }
	unsigned col() const { return _c; }

	void move_to(unsigned r, unsigned c) {		// clamped to the screen
		cursor(false);
		_r = r > _rows-1? _rows-1: r;
		_c = c > _cols-1? _cols-1: c;
		cursor(true);
	}

	void erase(unsigned r0, unsigned c0, unsigned r1, unsigned c1) {	// blank [(r0,c0), (r1,c1)) in reading order
		unsigned end = r1 * _cols + c1;
		if (end > _rows * _cols) end = _rows * _cols;
		cursor(false);
		for (unsigned k = r0 * _cols + c0; k < end; k++)
			draw(' ', k % _cols, k / _cols);
		cursor(true);
	}

	void clear() {					// blank everything, home the cursor
		_r = _c = 0;
		_cursor = false;	// display.clear() wipes the cursor too
		for (unsigned j = 0; j < _rows; j++)
			for (unsigned i = 0; i < _cols; i++)
				_buf[j][i] = ' ';
		display.clear();
		cursor(true);
	}

	void reverse(bool on) { _reverse = on; }	// attribute for subsequent characters

protected:
	// paint the cursor at (col, row); hiding repaints the cell from the buffer
	virtual void draw_cursor(unsigned, unsigned) = 0;

	// show or hide the cursor at the current position
	void cursor(bool on) {
		if (on == _cursor || _r >= _rows || _c >= _cols)
			return;
		if (on)
			draw_cursor(_c, _r);
		else
			put(_buf[_r][_c], _c, _r, false);
		_cursor = on;
	}

	// paint a cell: bit 7 is reverse video; invert flips it
	void put(char ch, unsigned i, unsigned j, bool invert) {
		bool flip = ((ch & 0x80) != 0) != invert;
		if (flip)
			display.setTextColor(_bg, _fg);
		display.setCursor(i * display.charWidth(), j * display.charHeight());
		display.print((char)(ch & 0x7f));
		if (flip)
			display.setTextColor(_fg, _bg);
	}

	char &cell(unsigned i, unsigned j) { return _buf[j][i]; }

	Display &display;

private:
	void draw(char ch, unsigned i, unsigned j) {
		if (j < _rows && i < _cols && _buf[j][i] != ch) {
			put(ch, i, j, false);
			_buf[j][i] = ch;
		}
	}

	void output(uint8_t b) {
		char ch = (char)b;
		switch(ch) {
		case 0x08:		// '\b' (non-destructive)
			if (_c > 0)
				_c--;
			else if (_r > 0) {
				_r--;
				_c = _cols - 1;
			}
			break;
		case 0x0d:		// '\r'
			_c = 0;
			return;
		case 0x0a:		// '\n'
			_r++;
			break;
		default:
			if (ch >= 0x20 && ch < 0x7f) {
				draw(_reverse? (char)(ch | 0x80): ch, _c, _r);
				if (++_c == _cols) {
					_c = 0;
					_r++;
				}
			}
		}
		if (_r == _rows) {
			// scroll
			_r--;
			for (unsigned j = 0; j < (_rows-1); j++)
				for (unsigned i = 0; i < _cols; i++)
					draw(_buf[j+1][i], i, j);
			for (unsigned i = 0; i < _cols; i++)
				draw(' ', i, _r);
		}
	}

	bool _cursor, _reverse;
	unsigned _r, _c, _rows, _cols;
	char _buf[R][C];
	uint16_t _fg, _bg;
	orientation_t _orient;
};
