OUT := build
CFLAGS := -O2 -Wall -Wextra -fstack-protector-strong -D_FORTIFY_SOURCE=2
HARDEN := -Wl,-z,relro,-z,now
CPP := $(CFLAGS) -std=c++17 -fvisibility=hidden -Wno-deprecated-declarations
VIEW_CFLAGS ?= $(shell pkg-config --cflags gio-2.0 sdl2 egl glesv2)
VIEW_LIBS ?= $(shell pkg-config --libs gio-2.0 sdl2 egl glesv2)

.PHONY: all media display verify test
all: media display
media: $(OUT)/worker $(OUT)/n6000_drv_video.so $(OUT)/check-va
display: $(OUT)/viewer
$(OUT):
	mkdir -p $@
$(OUT)/worker: media/host.cpp media/wire.hpp | $(OUT)
	$(CXX) $(CPP) $< -lva -lva-drm $(HARDEN) -o $@
$(OUT)/n6000_drv_video.so: media/driver.cpp media/wire.hpp | $(OUT)
	$(CXX) $(CPP) -shared -fPIC -pthread $< $(HARDEN) -o $@
$(OUT)/check-va: media/check-va.c | $(OUT)
	$(CC) $(CFLAGS) $< -lva -lva-drm $(HARDEN) -o $@
$(OUT)/viewer: display/viewer.c display/scanout.h | $(OUT)
	$(CC) $(CFLAGS) -Wno-unused-parameter $(VIEW_CFLAGS) $< $(VIEW_LIBS) $(HARDEN) -o $@
$(OUT)/test-wire: tests/wire.cpp media/wire.hpp | $(OUT)
	$(CXX) $(CPP) -pthread $< $(HARDEN) -o $@
verify:
	python3 -B tools/verify.py
$(OUT)/test-scanout: tests/scanout.c display/scanout.h | $(OUT)
	$(CC) $(CFLAGS) $(VIEW_CFLAGS) $< $(VIEW_LIBS) $(HARDEN) -o $@
test: verify $(OUT)/test-wire $(OUT)/test-scanout
	$(OUT)/test-scanout
	$(OUT)/test-wire
	python3 -B -m unittest discover -s tests -p 'test_*.py' -v
