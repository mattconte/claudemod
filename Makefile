# claudemod: MOD/S3M/XM module player. make builds the replayer library into
# build/ and the player, claudemod, here.
#
#   build/libclaudemodplayer.a  the loaders and the replayer (plain C++14, no
#                               SDL), for programs that play modules themselves
#   claudemod                   the player with its visualizer (SDL2)
#
# Needs a C++14 compiler and SDL2: sdl2-config (Homebrew's brew install sdl2,
# or a Linux distribution's libsdl2-dev), or on macOS SDL2.framework in
# /Library/Frameworks.
#
#   make                build the library and claudemod
#   make lib            just build/libclaudemodplayer.a, which needs no SDL
#   make clean

CXX		?= c++
AR		?= ar
B		:= build

CXXFLAGS	?= -g -O2
CXXFLAGS	+= -std=c++14 -Wall
CPPFLAGS	+= -MMD -MP

# The 5x7 font, font5x7.h: beside the sources, or in font5x7 next to this
# directory
FONT5X7		?= $(patsubst %/font5x7.h,%,$(firstword $(wildcard ./font5x7.h ../font5x7/font5x7.h)))

# SDL2, only for the player
SDL2_CONFIG	?= $(shell command -v sdl2-config 2>/dev/null)
ifneq ($(SDL2_CONFIG),)
SDL_CFLAGS	:= $(shell $(SDL2_CONFIG) --cflags)
SDL_LIBS	:= $(shell $(SDL2_CONFIG) --libs)
else ifeq ($(shell uname -s),Darwin)
SDL_CFLAGS	:= -F/Library/Frameworks -I/Library/Frameworks/SDL2.framework/Headers
SDL_LIBS	:= -F/Library/Frameworks -framework SDL2 -Wl,-rpath,/Library/Frameworks
endif

LIB		:= $(B)/libclaudemodplayer.a
LIB_OBJS	:= $(addprefix $(B)/,xmmodule.o modmodule.o s3mmodule.o xmplayer.o)
APP_OBJS	:= $(addprefix $(B)/,main.o font.o)

all: $(LIB) claudemod

lib: $(LIB)

$(LIB): $(LIB_OBJS)
	rm -f $@
	$(AR) rcs $@ $^

$(B)/%.o: %.cpp
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c -o $@ $<

# The objects that see SDL and the font
$(APP_OBJS): CPPFLAGS += $(SDL_CFLAGS) $(if $(FONT5X7),-I$(FONT5X7))

$(B)/font.o: | font5x7

font5x7:
	@test -n "$(FONT5X7)" || { echo "font5x7.h not found: put it beside the sources or set FONT5X7=<its directory>"; exit 1; }

claudemod: $(APP_OBJS) $(LIB)
	$(CXX) $(LDFLAGS) -o $@ $^ $(SDL_LIBS) -lm

clean:
	rm -rf $(B) claudemod

-include $(wildcard $(B)/*.d)

.PHONY: all lib clean font5x7
