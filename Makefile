CXX ?= c++
PKGS = gtk4 gtksourceview-5 libcmark-gfm pangomm-1.4 cairomm-1.0 fontconfig tinyxml2
MICRO = build/MicroTeX
MATH_TREE = build/microtex-layout
REV = 0e3707f6dafebb121d98b53c64364d16fefe481d
CPPFLAGS += $(shell pkg-config --cflags $(PKGS)) -isystem $(MATH_TREE)/src -DBUILD_GTK
CXXFLAGS += -std=c++17 -O2 -MMD -MP
LIBS = $(shell pkg-config --libs $(PKGS))
MATH_SOURCES = $(wildcard $(MICRO)/src/*.cpp) $(foreach dir,atom box core fonts utils res/builtin res/font res/parser res/reg res/sym platform/cairo,$(wildcard $(MICRO)/src/$(dir)/*.cpp))
MATH_OBJ = $(patsubst $(MICRO)/src/%.cpp,build/math/%.o,$(MATH_SOURCES))
APP_OBJ = $(patsubst src/%.cpp,build/%.o,$(wildcard src/*.cpp))
.PHONY: all
all: $(MATH_TREE)/.ready
	$(MAKE) build/scrollcase-editor
$(MICRO)/.ready:
	mkdir -p build
	git init $(MICRO)
	git -C $(MICRO) fetch --depth 1 https://github.com/NanoMichael/MicroTeX.git $(REV)
	git -C $(MICRO) checkout --detach FETCH_HEAD
	touch $@
$(MATH_TREE)/.ready: $(MICRO)/.ready patches/microtex-math-layout.patch
	mkdir -p $(MATH_TREE)
	cp -R $(MICRO)/src $(MATH_TREE)/
	patch --batch -p1 -d $(MATH_TREE) < patches/microtex-math-layout.patch
	touch $@
build/scrollcase-editor: $(APP_OBJ) $(MATH_OBJ) build/scrollcase-resources.o
	$(CXX) $(LDFLAGS) $^ $(LIBS) -o $@
build/scrollcase-resources.c: data/scrollcase.gresource.xml data/scrollcase.css
	@mkdir -p $(@D)
	glib-compile-resources --sourcedir=data --generate-source --target=$@ $<
build/scrollcase-resources.o: build/scrollcase-resources.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@
build/%.o: src/%.cpp | $(MATH_TREE)/.ready
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -Wall -Wextra -c $< -o $@
build/math/%.o: $(MICRO)/src/%.cpp $(MATH_TREE)/.ready
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -w -c $(MATH_TREE)/src/$*.cpp -o $@
-include $(APP_OBJ:.o=.d) $(MATH_OBJ:.o=.d)

.PHONY: check check-ui
check: all
	$(MAKE) build/editor-check
	./build/editor-check
check-ui: check
	$(MAKE) build/files-check
	./build/editor-check --gtk
	./build/files-check
build/editor-check: tests/editor.cpp
build/files-check: tests/files.cpp
build/editor-check build/files-check: $(filter-out build/main.o,$(APP_OBJ)) $(MATH_OBJ) Makefile
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -UNDEBUG $(LDFLAGS) $(filter %.cpp,$^) $(filter %.o,$^) $(LIBS) -o $@

PREFIX ?= $(HOME)/.local
.PHONY: install
install: all
	sh build-aux/install.sh "$(DESTDIR)$(PREFIX)" "$(MICRO)"

.PHONY: deb
deb:
	$(MAKE) -f debian/rules binary-arch OUTPUT_DIR=build FILES_LIST=
