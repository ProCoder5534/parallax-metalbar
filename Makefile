CXX      := g++
TARGET   := metalbar
SRCS     := src/main.cpp src/theme.cpp src/i3_ipc.cpp src/apps.cpp src/status.cpp src/pins.cpp src/ui.cpp
OBJS     := $(SRCS:.cpp=.o)
PKGS     := x11 xext xrandr cairo cairo-xlib pangocairo gdk-pixbuf-2.0

CXXFLAGS := -std=c++20 -O2 -Wall -Wextra -Wpedantic -MMD -MP $(shell pkg-config --cflags $(PKGS))
LDFLAGS  := $(shell pkg-config --libs $(PKGS)) -pthread
DEPS     := $(OBJS:.o=.d)

.PHONY: all clean install run deb

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CXX) $(OBJS) -o $@ $(LDFLAGS)

src/%.o: src/%.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

-include $(DEPS)

clean:
	rm -f $(OBJS) $(DEPS) $(TARGET)

install: $(TARGET)
	install -Dm755 $(TARGET) /usr/local/bin/$(TARGET)

deb: all
	chmod +x packaging/build-deb.sh
	./packaging/build-deb.sh

run: $(TARGET)
	./$(TARGET)
