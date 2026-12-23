SRCDIR := ../../src
CPPFLAGS:= -I$(SRCDIR) -DUNDOCUMENTED_OPS -DDEBUGGING=0x400 -DZ80TEST
CXXFLAGS:= -g -fno-operator-names -Wall
OBJECTS := z80test.o z80.o memory.o machine.o deltaq.o linuxmachine.o ansi_kbd.o

all: z80test tests.me sum

z80test: $(OBJECTS)
	g++ -o $@ $+ $(LDLIBS)

%.o: $(SRCDIR)/%.cpp $(SRCDIR)/%.h
	g++ $(CXXFLAGS) $(CPPFLAGS) -o $@ -c $<

tests.me: z80test
	./z80test tests.in > $@

sum: tests.me
	md5sum $<

clean:
	rm -f z80test tests.me $(OBJECTS)
