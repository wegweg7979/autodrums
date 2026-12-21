.PHONY: clean distclean run samples

# Samples are optional (both frontends ship a synthesized kit), so the
# default target only builds the binary. `make samples` fetches the
# MusicRadar library (267 MB, https) for those who want it.
all: autodrums

samples:
	curl -fL --retry 3 -o musicradar-drum-samples.zip 'https://cdn.mos.musicradar.com/audio/samples/musicradar-drum-samples.zip'
	python3 -m zipfile -e musicradar-drum-samples.zip .
	rm musicradar-drum-samples.zip

autodrums.o: main.cpp
	g++ -o $@ -c -std=c++20 -O2 -pipe -fPIC -fstack-protector-strong -Wall -Wextra -Wshadow -Wpedantic -Wno-parentheses -Wfatal-errors -Wvla -pthread -DAUTODRUMS_VERSION=\"1.3.0\" `pkg-config --cflags sdl2` $<

autodrums: autodrums.o
	g++ -o $@ $< `pkg-config --libs sdl2` -lSDL2_mixer

run: autodrums
	./autodrums

clean:
	rm -f autodrums.o *.zip

distclean: clean
	rm -f autodrums
	rm -rf musicradar-drum-samples
