#pragma once
#include <string>
#include <vector>

// The parser counts UTF-8 bytes. GTK counts characters, including one extra
// character for each child anchor in the Write buffer.
struct ByteOffset {
    int value;
};
struct SourceOffset {
    int value;
};
struct ProjectionOffset {
    int value;
    SourceOffset without_anchors(int preceding) const {
        return {value - preceding};
    }
};

class TextIndex {
  public:
    void index_text(const std::string &text);
    SourceOffset source(ByteOffset byte) const;
    ByteOffset byte(SourceOffset source) const {
        return {bytes.at(source.value)};
    }

    // Anchors belong to the last Write projection. They can outlive changes
    // to the source text until the next synchronization.
    void clear_anchors() {
        anchors.clear();
    }
    void append_anchor(ProjectionOffset position);
    ByteOffset anchor_byte(size_t i) const {
        return byte({anchors.at(i)});
    }
    enum class Side { BeforeAnchors, AfterAnchors };
    ProjectionOffset project(SourceOffset source, Side side = Side::BeforeAnchors) const;

  private:
    std::vector<int> bytes;
    std::vector<int> anchors;
};
