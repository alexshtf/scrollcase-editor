CXX ?= c++
PKGS = gtk4 gtksourceview-5 libcmark-gfm pangomm-1.4 cairomm-1.0 fontconfig tinyxml2
MICRO = build/MicroTeX
MATH_TREE = build/microtex-layout
REV = 0e3707f6dafebb121d98b53c64364d16fefe481d
APP_CPPFLAGS = $(CPPFLAGS) $(shell pkg-config --cflags $(PKGS)) -isystem $(MATH_TREE)/src -DBUILD_GTK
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
	$(CC) $(APP_CPPFLAGS) $(CFLAGS) -c $< -o $@
build/%.o: src/%.cpp | $(MATH_TREE)/.ready
	@mkdir -p $(@D)
	$(CXX) $(APP_CPPFLAGS) $(CXXFLAGS) -Wall -Wextra -c $< -o $@
build/math/%.o: $(MICRO)/src/%.cpp $(MATH_TREE)/.ready
	@mkdir -p $(@D)
	$(CXX) $(APP_CPPFLAGS) $(CXXFLAGS) -w -c $(MATH_TREE)/src/$*.cpp -o $@
-include $(APP_OBJ:.o=.d) $(MATH_OBJ:.o=.d)

.PHONY: check check-ui
check: all
	$(MAKE) build/editor-check build/session-check
	./build/editor-check
	./build/session-check
check-ui: check
	$(MAKE) build/files-check
	$(GTK_RUNNER) ./build/editor-check --gtk
	$(GTK_RUNNER) ./build/files-check
build/editor-check: tests/editor.cpp
build/session-check: tests/document_session.cpp build/document_session.o build/file_format.o Makefile
	$(CXX) $(APP_CPPFLAGS) $(CXXFLAGS) -UNDEBUG $(LDFLAGS) $(filter %.cpp %.o,$^) $(shell pkg-config --libs gio-2.0) -o $@
build/files-check: tests/files.cpp
build/editor-check build/files-check: $(filter-out build/main.o,$(APP_OBJ)) $(MATH_OBJ) Makefile
	$(CXX) $(APP_CPPFLAGS) $(CXXFLAGS) -UNDEBUG $(LDFLAGS) $(filter %.cpp,$^) $(filter %.o,$^) $(LIBS) -o $@

# The external driver must build without the editor's headers, objects or resources.
E2E_PKGS = 'catch2-with-main >= 3' atspi-2 dbus-1 xtst x11 gtk4
E2E_OBJ = $(patsubst tests/e2e/%.cpp,build/e2e/%.o,$(wildcard tests/e2e/*.cpp))
.PHONY: check-e2e check-all e2e-deps
e2e-deps:
	@pkg-config --print-errors --exists $(E2E_PKGS)
build/e2e/%.o: tests/e2e/%.cpp Makefile | e2e-deps
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(shell pkg-config --cflags $(E2E_PKGS)) $(CXXFLAGS) -Wall -Wextra -c $< -o $@
build/e2e-check: $(E2E_OBJ)
	$(CXX) $(LDFLAGS) $^ $(shell pkg-config --libs $(E2E_PKGS)) -o $@
-include $(E2E_OBJ:.o=.d)

ifeq ($(SCROLLCASE_BIN),)
check-e2e: all
endif
check-all: GTK_RUNNER = sh build-aux/test-session.sh
check-all: check-ui
check-e2e check-all: build/e2e-check
	sh build-aux/test-session.sh --e2e ./build/e2e-check $(E2E_ARGS)

PREFIX ?= $(HOME)/.local
.PHONY: install
install: all
	sh build-aux/install.sh "$(DESTDIR)$(PREFIX)" "$(MICRO)"

.PHONY: deb
deb:
	$(MAKE) -f debian/rules binary-arch OUTPUT_DIR=build FILES_LIST=
