TOOLCHAIN := $(OO_PS4_TOOLCHAIN)
CC        := clang
CXX       := clang++
LD        := ld.lld
​TITLE      := PS4 DISK ANALYZER
VERSION    := 01.00
TITLE_ID   := BREW00002
CONTENT_ID := IV0000-$(TITLE_ID)_00-PS4DISKANALYZER0
​ODIR := build
SDIR := src
JBCDIR := libjbc
​LIBS := -lc -lkernel -lc++ -lm 
-lSceVideoOut -lSceGnmDriver -lSceSysmodule 
-lScePad -lSceUserService -lSceSystemService 
-lSceAudioOut -lSceIme -lSceNet -lSDL2
​CFLAGS   := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -c -O2 
-isysroot $(TOOLCHAIN) -isystem (TOOLCHAIN)/include -I(JBCDIR)
CXXFLAGS := (CFLAGS) -isystem(TOOLCHAIN)/include/c++/v1 -std=c++17
LDFLAGS  := -m elf_x86_64 -pie --script (TOOLCHAIN)/link.x --eh-frame-hdr \
-L(TOOLCHAIN)/lib (LIBS)(TOOLCHAIN)/lib/crt1.o
​CPPFILES := (wildcard(SDIR)/.cpp)
JBCFILES := (wildcard(JBCDIR)/.c)
OBJS     := (patsubst(SDIR)/%.cpp,(ODIR)/\%.o,(CPPFILES)) 
(patsubst(JBCDIR)/%.c,(ODIR)/jbc_\%.o,(JBCFILES))
​PKGTOOL      := $(TOOLCHAIN)/bin/linux/PkgTool.Core
CREATE_FSELF := $(TOOLCHAIN)/bin/linux/create-fself
CREATE_GP4   := $(TOOLCHAIN)/bin/linux/create-gp4
​all: $(CONTENT_ID).pkg
​$(ODIR):
mkdir -p $(ODIR)
​$(ODIR)/%.o: (SDIR)/\%.cpp \vert{}(ODIR)
(CXX)(CXXFLAGS) -o $@ $<
​$(ODIR)/jbc_%.o: (JBCDIR)/\%.c \vert{}(ODIR)
(CC)(CFLAGS) -o $@ $<
​(ODIR)/app.elf:(OBJS)
(LD)(OBJS) -o $@ $(LDFLAGS)
​pkg/eboot.bin: (ODIR)/app.elf
$(CREATE_FSELF) -in=$< -out=(ODIR)/app.oelf -eboot=$@ --paid 0x3800000000000010
​pkg/sce_sys/param.sfo: Makefile
(PKGTOOL) sfo_new@
(PKGTOOL) sfo_setentry@ APP_TYPE --type Integer --maxsize 4 --value 1
(PKGTOOL) sfo_setentry@ APP_VER --type Utf8 --maxsize 8 --value '(VERSION)'
$(PKGTOOL) sfo_setentry$@ ATTRIBUTE --type Integer --maxsize 4 --value 0
$(PKGTOOL) sfo_setentry$@ CATEGORY --type Utf8 --maxsize 4 --value 'gd'
$(PKGTOOL) sfo_setentry$@ CONTENT_ID --type Utf8 --maxsize 48 --value '(CONTENT_ID)'
(PKGTOOL) sfo_setentry@ DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0
(PKGTOOL) sfo_setentry@ FORMAT --type Utf8 --maxsize 4 --value 'obs'
(PKGTOOL) sfo_setentry@ PARENTAL_LEVEL --type Integer --maxsize 4 --value 1
(PKGTOOL) sfo_setentry@ SYSTEM_VER --type Integer --maxsize 4 --value 0
(PKGTOOL) sfo_setentry@ TITLE --type Utf8 --maxsize 128 --value '(TITLE)'
$(PKGTOOL) sfo_setentry$@ TITLE_ID --type Utf8 --maxsize 12 --value '(TITLE_ID)'
(PKGTOOL) sfo_setentry@ VERSION --type Utf8 --maxsize 8 --value '$(VERSION)'
​pkg/sce_module/libc.prx:
mkdir -p pkg/sce_module
cp $(TOOLCHAIN)/bin/data/modules/libc.prx $@
​pkg/sce_module/libSceFios2.prx:
mkdir -p pkg/sce_module
cp $(TOOLCHAIN)/bin/data/modules/libSceFios2.prx $@
​pkg/pkg.gp4: pkg/eboot.bin pkg/sce_sys/param.sfo pkg/sce_module/libc.prx pkg/sce_module/libSceFios2.prx
$(CREATE_GP4) -out @ -content-id=(CONTENT_ID) -files "eboot.bin sce_sys/param.sfo sce_sys/icon0.png sce_module/libc.prx sce_module/libSceFios2.prx"
​$(CONTENT_ID).pkg: pkg/pkg.gp4
(PKGTOOL) pkg_build< .
​clean:
rm -rf $(ODIR) pkg/eboot.bin pkg/sce_sys/param.sfo pkg/pkg.gp4 pkg/sce_module/*.prx *.pkg
​.PHONY: all clean
