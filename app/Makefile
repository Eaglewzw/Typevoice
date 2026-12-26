CXX := g++
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra
PKG_CFLAGS := $(shell pkg-config --cflags gtk+-3.0 x11 xi xtst libpulse-simple alsa libcurl)
PKG_LIBS := $(shell pkg-config --libs gtk+-3.0 x11 xi xtst libpulse-simple alsa libcurl) -lpthread

TARGET := typevoice
SRCS := main.cpp typevoice_core.cpp typevoice_ui.cpp
OBJS := $(SRCS:.cpp=.o)

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PKG_LIBS)

%.o: %.cpp typevoice_core.h typevoice_ui.h ../common/history_text.h
	$(CXX) $(CXXFLAGS) $(PKG_CFLAGS) -c $< -o $@

clean:
	rm -f $(OBJS) $(TARGET)

.PHONY: all clean
