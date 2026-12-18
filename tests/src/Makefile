all:
	cmake -S . -B build
	$(MAKE) -C build
	$(MAKE) run

clean:
	rm -rf build

run:
	./build/test
