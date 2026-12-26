CXX := g++
CXXFLAGS := -std=c++20 -O2 -Wall -Wextra -MMD -MP
PKGS := gtk+-3.0 webkit2gtk-4.1 x11 xi xtst libpulse-simple alsa libcurl
PKG_CFLAGS := $(shell pkg-config --cflags $(PKGS))
PKG_LIBS := $(shell pkg-config --libs $(PKGS)) -lpthread

TARGET := typevoice
SRCS := main.cpp typevoice_core.cpp typevoice_ui.cpp hud.cpp tray.cpp wav.cpp resource_monitor.cpp
OBJS := $(SRCS:.cpp=.o)

all: $(TARGET)

$(TARGET): $(OBJS) .build/resources.o
	$(CXX) $^ -o $@ $(PKG_LIBS)

.build/resources.o: resources.xml desktop.html ../assets/sounds/start.wav ../assets/sounds/stop.wav ../assets/samples/asr_zh.wav ../assets/icon.png
	mkdir -p .build
	glib-compile-resources $< --sourcedir=. --sourcedir=../assets --generate-source --target=.build/resources.c
	$(CC) -O2 $(PKG_CFLAGS) -c .build/resources.c -o $@

%.o: %.cpp typevoice_core.h typevoice_ui.h
	$(CXX) $(CXXFLAGS) $(PKG_CFLAGS) -c $< -o $@

-include $(OBJS:.o=.d)
clean:
	rm -rf $(OBJS) $(OBJS:.o=.d) .build $(TARGET)

.PHONY: all clean test

test: $(TARGET)
	$(CXX) -std=c++20 -I. $(PKG_CFLAGS) ../tests/client_tests.cpp typevoice_core.o wav.o .build/resources.o -o .build/client-tests $(PKG_LIBS)
	@dir=$$(mktemp -d) || exit 1; trap 'rm -rf "$$dir"' EXIT; \
		HOME="$$dir" XDG_CONFIG_HOME="$$dir/.config" TYPEVOICE_TEST_HOME="$$dir" .build/client-tests
