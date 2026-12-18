# make            build/fruitchess.elf (needs phoned running on the console)
# make release    build/install-fruitchess.elf, the installer
# make send PS5=<console ip>
# make test       the PC tests (no network, no console): a fake Lichess on 127.0.0.1
# make live       a PC check against the real lichess.org that needs no account (TLS, certificates, a streamed answer)
# make ta         rewrite net/trust_anchors.h from the build image's root certificates
# On Windows: build.ps1 runs these in Docker.
# Needs FruitBasket's source for its SDK (see FRUITBASKET below).
APP := fruitchess
NET_SRCS := net/conn.c net/http.c net/stream.c net/rng.c
LI_SRCS  := json.c lichess.c signin.c
GAME_SRCS := chess.c draw.c bc7.c
APP_SRCS := $(NET_SRCS) $(LI_SRCS) $(GAME_SRCS)
# page 3, the board, is the live page: its picture is repainted and the controller is read there
APP_CFLAGS := -DPHONE_LIVE_PAGE=3 -DPHONE_LIVE_PAD=1 -Inet -I. -Ivendor/bearssl/inc
APP_LIBS := build/libbearssl.a -lSceNet -lSceRandom
# FruitBasket's source (its SDK builds the app): a clone next to this folder, or FRUITBASKET=/path/to/FruitBasket
FRUITBASKET ?= ../FruitBasket
ifeq ($(wildcard $(FRUITBASKET)/sdk/app.mk),)
$(error FruitBasket not found at $(FRUITBASKET): git clone --branch v0.3.3 https://github.com/hadobedo/FruitBasket next to this folder, or set FRUITBASKET=)
endif
export FRUITBASKET
# the PC tests (the SDK's own "make test" is for a single test.c: APP_TEST hands the target to the rules below)
TESTS := test_chess test_draw test_stream test_lichess test_signin test_app
APP_TEST := $(addprefix build/host/,$(TESTS))
include $(FRUITBASKET)/sdk/app.mk

HDRS := net/net.h net/trust_anchors.h $(wildcard *.h)
$(B)/$(APP).elf: $(B)/libbearssl.a $(HDRS)

# ---- BearSSL (vendor/bearssl, MIT): one static library for the console, one for the PC tests
BR_SRCS := $(wildcard vendor/bearssl/src/*.c vendor/bearssl/src/*/*.c)
BR_FLAGS := -O2 -w -Ivendor/bearssl/inc -Ivendor/bearssl/src
vpath %.c $(sort $(dir $(BR_SRCS)))
BR_OBJS := $(patsubst %.c,$(B)/br/%.o,$(notdir $(BR_SRCS)))
$(B)/br/%.o: %.c
	@mkdir -p $(B)/br
	@$(CC) -target x86_64-sie-ps5 $(BR_FLAGS) -c -o $@ $<
$(B)/libbearssl.a: $(BR_OBJS)
	@rm -f $@
	@llvm-ar rcs $@ $(BR_OBJS)

# ---- PC builds
HB := $(B)/host
HOSTCC ?= cc
HOST_CFLAGS := -std=gnu11 -O1 -g -Wall -Wno-unused-function -Wno-deprecated-declarations -D_GNU_SOURCE -Inet -I. -Itests -Ivendor/bearssl/inc
HBR_OBJS := $(patsubst %.c,$(HB)/br/%.o,$(notdir $(BR_SRCS)))
$(HB)/br/%.o: %.c
	@mkdir -p $(HB)/br
	@$(HOSTCC) $(BR_FLAGS) -c -o $@ $<
$(HB)/libbearssl.a: $(HBR_OBJS)
	@rm -f $@
	@ar rcs $@ $(HBR_OBJS)

$(HB)/live_lichess: tests/live_lichess.c $(NET_SRCS) $(HDRS) $(HB)/libbearssl.a
	$(HOSTCC) $(HOST_CFLAGS) -o $@ tests/live_lichess.c $(NET_SRCS) $(HB)/libbearssl.a
live: $(HB)/live_lichess
	$(HB)/live_lichess

# the tests: built with the address and undefined-behavior sanitizers, against a fake Lichess on 127.0.0.1 (tests/fake_lichess.c)
SAN ?= -fsanitize=address,undefined -fno-omit-frame-pointer
T_HDRS := $(HDRS) $(wildcard tests/*.h)
FAKE := tests/fake_lichess.c chess.c
$(HB)/test_chess: tests/test_chess.c chess.c
$(HB)/test_draw: tests/test_draw.c draw.c chess.c bc7.c
$(HB)/test_stream: tests/test_stream.c $(FAKE) $(NET_SRCS) $(HB)/libbearssl.a
$(HB)/test_lichess: tests/test_lichess.c $(FAKE) json.c lichess.c $(NET_SRCS) $(HB)/libbearssl.a
$(HB)/test_signin: tests/test_signin.c $(FAKE) json.c lichess.c signin.c $(NET_SRCS) $(HB)/libbearssl.a
$(HB)/test_app: tests/test_app.c tests/phone_stub.c $(FAKE) app.c draw.c bc7.c $(LI_SRCS) $(NET_SRCS) $(HB)/libbearssl.a $(B)/app_gen.h
$(HB)/test_%: $(T_HDRS)
	@mkdir -p $(HB)
	$(HOSTCC) $(HOST_CFLAGS) $(SAN) -I$(RT) -I$(B) -o $@ $(filter %.c,$^) $(filter %.a,$^) -lpthread -lm
test: $(addprefix $(HB)/,$(TESTS))
	@for t in $(TESTS); do echo "== $$t"; $(HB)/$$t || exit 1; done; echo "all tests passed"

pieces.h: tools/make_pieces.py
	python3 tools/make_pieces.py $@
ta:
	sh tools/mkta.sh

.PHONY: live test ta
