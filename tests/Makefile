# Host tests for the firmware's hardware-free modules.
CC      ?= gcc
CFLAGS  := -std=gnu17 -O1 -g -Wall -Wextra -Werror -Wshadow -fsanitize=address,undefined -I../main/include
PYTHON  ?= python3

all: test_url_name test_zipr test_htidx test_ftplist test_jsonq fix/basic.zip
	./test_url_name
	./test_zipr fix
	./test_htidx
	./test_ftplist
	./test_jsonq

test_url_name: test_url_name.c ../main/dos/url_name.c ../main/include/url_name.h
	$(CC) $(CFLAGS) -o $@ test_url_name.c ../main/dos/url_name.c

test_htidx: test_htidx.c ../main/dos/htidx.c ../main/dos/url_name.c ../main/include/htidx.h
	$(CC) $(CFLAGS) -o $@ test_htidx.c ../main/dos/htidx.c ../main/dos/url_name.c

test_ftplist: test_ftplist.c ../main/dos/ftplist.c ../main/include/ftplist.h
	$(CC) $(CFLAGS) -o $@ test_ftplist.c ../main/dos/ftplist.c

test_jsonq: test_jsonq.c ../main/dos/jsonq.c ../main/include/jsonq.h
	$(CC) $(CFLAGS) -o $@ test_jsonq.c ../main/dos/jsonq.c

# zlib stands in for the ROM inflater
test_zipr: test_zipr.c zinf_zlib.c ../main/dos/zipr.c ../main/include/zipr.h
	$(CC) $(CFLAGS) -o $@ test_zipr.c zinf_zlib.c ../main/dos/zipr.c -lz

fix/basic.zip: zipr_gen_fixtures.py
	$(PYTHON) -I zipr_gen_fixtures.py fix

clean:
	rm -rf test_url_name test_zipr test_htidx test_ftplist test_jsonq fix

.PHONY: all clean
