# Build the plugin with 32-bit MinGW (tSIP is a 32-bit application):
#   Linux:   sudo apt install g++-mingw-w64-i686 && make
#   Windows: MSYS2 mingw32 shell: make CROSS=
# The tSIP source tree is expected at ../tSIP/tSIP/phone/ (Phone.h etc.).

CROSS   ?= i686-w64-mingw32-
CXX     = $(CROSS)g++
WINDRES = $(CROSS)windres
OUTDIR  ?= bin/Release
OBJDIR  ?= obj/Release

CXXFLAGS += -O2 -Wall -fshort-enums -DBUILD_DLL -Ijsoncpp/include
LDFLAGS  += -shared -s -static -Wl,--add-stdcall-alias

SRCS = CommThread.cpp CustomConf.cpp HidDevice.cpp Log.cpp PluginV2.cpp Utils.cpp \
       jsoncpp/src/lib_json/json_reader.cpp jsoncpp/src/lib_json/json_value.cpp jsoncpp/src/lib_json/json_writer.cpp
OBJS = $(patsubst %.cpp,$(OBJDIR)/%.o,$(SRCS)) $(OBJDIR)/resource.o
DLL  = $(OUTDIR)/PhoneGiantTelecomV2.dll

all: $(DLL)

$(DLL): $(OBJS)
	@mkdir -p $(OUTDIR)
	$(CXX) $(LDFLAGS) -o $@ $(OBJS) -lhid -lsetupapi -luser32

$(OBJDIR)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OBJDIR)/resource.o: resource.rc
	@mkdir -p $(dir $@)
	$(WINDRES) $< -O coff -o $@

clean:
	rm -rf obj

.PHONY: all clean
