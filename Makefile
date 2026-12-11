# make          build the test images (dosfstools, mtools, python3) and run every test
CC     ?= cc
CFLAGS ?= -std=gnu11 -O2 -Wall -Wextra -Werror -Isrc -Itests
IMG     = tests/images

test: $(IMG)
	$(CC) $(CFLAGS) tests/test_msc.c src/msc.c tests/fake_stick.c -o tests/test_msc && tests/test_msc
	$(CC) $(CFLAGS) tests/test_fat.c src/fat_ro.c -o tests/test_fat && tests/test_fat $(IMG)/f16.img $(IMG)/f32.img $(IMG)/f32mbr.img $(IMG)/f32gpt.img
	$(CC) $(CFLAGS) tests/test_stick.c src/msc.c tests/fake_stick.c src/fat_ro.c -o tests/test_stick && tests/test_stick $(IMG)/f32.img && tests/test_stick $(IMG)/f16.img
	$(CC) $(CFLAGS) tests/test_hint.c src/fat_ro.c -o tests/test_hint && tests/test_hint $(IMG)/hint.img
	$(CC) $(CFLAGS) tests/test_fm1_stick.c src/fm1_stick.c src/msc.c src/fat_ro.c tests/fake_stick.c -o tests/test_fm1_stick && tests/test_fm1_stick $(IMG)/f32.img

$(IMG):
	sh tests/mkimage.sh $(IMG)

clean:
	rm -rf $(IMG) tests/test_msc tests/test_fat tests/test_stick tests/test_hint tests/test_fm1_stick
.PHONY: test clean
