#pragma once

#include "../BookLibrary.h"
#include <helpers/bible/Reader.h>
#include <helpers/ui/ReaderNavigationHint.h>
#if UI_BUTTON_READER_HINT
#include <helpers/ui/SmallMessageText.h>
#endif

class ReaderScreen : public UIScreen {
  enum Level { Books, Chapters, Sections, Text };
  UITask* _task;
  DisplayDriver* _display;
  Level _level = Books;
  uint8_t _slots[mesh::books::kSlots];
  char _titles[mesh::books::kSlots][mesh::books::kTitle];
  uint32_t _catalog = 0, _catalog_version = 0, _titled = 0;
  unsigned _count = 0, _book = 0, _chapter = 0, _section = 0;
  unsigned _first_book = 0, _first_chapter = 0, _first_section = 0;
  uint16_t _offset = 0, _previous = 0, _next = 0;
  bool _ok = false;
  mesh::books::Book _selected;
  mesh::books::Chapter _chapter_info;
  char _section_title[mesh::books::kSectionTitle];
  char _text[mesh::books::kPlain + 1];
#if UI_READER_TOUCH_BAR
  mesh::ui::TouchNavigationBar _touch_bar;
#endif

  void read() {
    _offset = _next = _previous = 0;
    auto& library = mesh::books::library;
    auto& store = the_mesh.readerStore();
    const unsigned index = _chapter_info.first + _section;
    _section_title[0] = 0;
    library.sectionTitle(store, _slots[_book], _selected, index, _section_title);
    _ok = library.passage(store, _slots[_book], index, _text);
  }

  void back() {
    if (_level == Books) _task->closeReader();
    else _level = Level(_level - 1);
  }

#if UI_BUTTON_READER_HINT
  int drawButtonHints(DisplayDriver& display, int bottom, int line_height) const {
    mesh::ui::SmallMessageText compact(display);
    const bool small = display.useSmallMessageFont();
    DisplayDriver& text = small ? static_cast<DisplayDriver&>(compact) : display;
    const char* full = _level == Books ? "1x Next  2x Open  Hold Exit"
        : _level == Text ? "1x Next  2x Prev  Hold Back" : "1x Next  2x Open  Hold Back";
    mesh::ui::ButtonReaderHintLayout hint = {
        0, small ? compact.lineHeight() : line_height, 1, {full, nullptr, nullptr}};
    if (text.getTextWidth(full) > text.width()) {
      hint.line_count = 2;
      hint.lines[0] = _level == Text ? "1x Next  2x Prev" : "1x Next  2x Open";
      hint.lines[1] = _level == Books ? "Hold Exit" : "Hold Back";
      if (text.getTextWidth(hint.lines[0]) > text.width()) {
        hint.line_count = 3;
        hint.lines[2] = hint.lines[1];
        hint.lines[1] = _level == Text ? "2x Prev" : "2x Open";
        hint.lines[0] = "1x Next";
      }
    }
    hint.top = bottom - hint.line_count * hint.line_height;
    if (hint.top < 0) hint.top = 0;
    mesh::ui::drawButtonReaderHint(text, hint);
    return hint.top;
  }
#endif

  static void move(unsigned& index, unsigned count, bool forward, bool jump) {
    if (!count) return;
    if (!jump) index = (index + (forward ? 1 : count - 1)) % count;
    else if (forward) index = index + 10 < count ? index + 10 : count - 1;
    else index = index > 10 ? index - 10 : 0;
  }

public:
  ReaderScreen(UITask* task, DisplayDriver* display) : _task(task), _display(display) {}
  bool flush() { return true; }
  void open() {
    _level = Books;
    _count = _book = 0;
    _first_book = 0;
    _titled = 0;
    auto& library = mesh::books::library;
    _catalog = library.bookSlots(the_mesh.readerStore());
    _catalog_version = library.catalogVersion();
    for (uint32_t pending = _catalog; pending; pending &= pending - 1) {
      _slots[_count++] = __builtin_ctz(pending);
    }
  }
#if UI_READER_TOUCH_BAR
  const mesh::ui::TouchNavigationBar* readerTouchBar() const { return &_touch_bar; }
#endif

  bool handleInput(char c) override {
    const unsigned key = static_cast<uint8_t>(c);
    if (key == KEY_CANCEL) { back(); return true; }
    bool select = key == KEY_ENTER || key == KEY_SELECT;
    const bool previous = key == KEY_PREV || key == KEY_LEFT || key == KEY_UP;
    const bool next = key == KEY_NEXT || key == KEY_RIGHT || key == KEY_DOWN;
#if (defined(PIN_USER_BTN) || defined(PIN_USER_BTN_ANA)) && !defined(UI_HAS_NAV_INPUT) && !UI_HAS_JOYSTICK && !UI_READER_TOUCH_BAR
    // One button: click to advance, double-click to select, hold to go back.
    select |= _level != Text && key == KEY_PREV;
#endif
    if (select) {
      auto& library = mesh::books::library;
      auto& store = the_mesh.readerStore();
      if (_level == Books && _count) {
        if (library.book(store, _slots[_book], _selected, true)) {
          _chapter = _first_chapter = 0;
          _level = Chapters;
        } else open();
      } else if (_level == Chapters) {
        if (library.chapter(store, _slots[_book], _chapter, _chapter_info)) {
          _section = _first_section = 0;
          _level = Sections;
        } else open();
      } else if (_level == Sections) { _level = Text; read(); }
      else if (_level == Text) back();
    } else if (next || previous) {
      const bool jump = key == KEY_UP || key == KEY_DOWN;
      if (_level == Books) move(_book, _count, next, jump);
      else if (_level == Chapters) move(_chapter, _selected.chapters, next, jump);
      else if (_level == Sections) move(_section, _chapter_info.count, next, jump);
      else if (!jump && _ok && next && _text[_next]) _offset = _next;
      else if (!jump && _ok && previous && _offset) _offset = _previous;
      else if (next && _section + 1 < _chapter_info.count) { ++_section; read(); }
      else if (previous && _section) { --_section; read(); }
    } else return false;
    return true;
  }

  int render(DisplayDriver&) override {
    using mesh::bible::kReaderLineBytes;
    auto& display = *_display;
    display.setCompactText(false);
    display.setTextSize(1);
    const int lineHeight = display.textLineHeight();
    const int width = display.width();
    int top = lineHeight + 2, bottom = display.height();
#if UI_READER_TOUCH_BAR
    top = mesh::ui::readerTouchHeaderHeight(lineHeight);
    _touch_bar = mesh::ui::makeReaderTouchBar(display, bottom, top);
    _touch_bar.header_back = true;
    bottom = _touch_bar.top;
    const char* buttons[] = {"<<", "<", ">", ">>", "OK"};
    display.setColor(UIColor::secondary_txt);
    for (int i = 0; i < 5; ++i)
      display.drawTextCentered(width * (2 * i + 1) / 10, bottom + 3, buttons[i]);
#elif UI_BUTTON_READER_HINT
    bottom = drawButtonHints(display, bottom, lineHeight);
#endif
    char header[mesh::books::kSectionTitle];
    char filtered[kReaderLineBytes];
    if (_level == Books) snprintf(header, sizeof(header), "Reader / Books");
    else if (_level == Chapters) snprintf(header, sizeof(header), "Chapters %u/%u", _chapter + 1, _selected.chapters);
    else if (_level == Sections) snprintf(header, sizeof(header), "Sections %u/%u", _section + 1, _chapter_info.count);
    else if (_section_title[0]) memcpy(header, _section_title, strlen(_section_title) + 1);
    else snprintf(header, sizeof(header), "Section %u/%u", _section + 1, _chapter_info.count);
    display.setColor(UIColor::secondary_txt);
    display.translateUTF8ToBlocks(filtered, header, sizeof(filtered));
    display.drawTextEllipsized(0, 0, width, filtered);
    display.setColor(UIColor::primary_txt);

    char label[kReaderLineBytes];
    const int rows = bottom > top ? (bottom - top) / lineHeight : 0;
    if (_level != Text) {
      auto& library = mesh::books::library;
      auto& store = the_mesh.readerStore();
      if (_level == Books && (_catalog_version != library.catalogVersion()
          || _catalog != library.bookSlots(store))) open();
      const unsigned count = _level == Books ? _count : _level == Chapters ? _selected.chapters : _chapter_info.count;
      const unsigned index = _level == Books ? _book : _level == Chapters ? _chapter : _section;
      unsigned& first = _level == Books ? _first_book : _level == Chapters ? _first_chapter : _first_section;
      const unsigned visible = rows;
      if (visible) {
        const unsigned last_first = count > visible ? count - visible : 0;
        if (first > last_first) first = last_first;
        if (index < first) first = index;
        else if (index - first >= visible) first = index - visible + 1;
      }
      for (unsigned row = first; row < count && row - first < visible; ++row) {
        mesh::books::Book book;
        mesh::books::Chapter chapter;
        char section_title[mesh::books::kSectionTitle];
        const char* name = nullptr;
        if (_level == Books) {
          const unsigned slot = _slots[row];
          const uint32_t bit = uint32_t(1) << slot;
          if (!(_titled & bit) && library.book(store, slot, book)) {
            memcpy(_titles[slot], book.title, strlen(book.title) + 1);
            _titled |= bit;
          }
          if (_titled & bit) name = _titles[slot];
        }
        if (_level == Chapters && library.chapter(store, _slots[_book], row, chapter)) name = chapter.title;
        if (_level == Sections && library.sectionTitle(store, _slots[_book], _selected,
                                                       _chapter_info.first + row, section_title)) name = section_title;
        const char marker = row == index ? '>' : ' ';
        if (name) snprintf(label, sizeof(label), "%c %s", marker, name);
        else if (_level == Sections) snprintf(label, sizeof(label), "%c Section %u", marker, row + 1);
        else snprintf(label, sizeof(label), "%c %u", marker, row + 1);
        display.translateUTF8ToBlocks(filtered, label, sizeof(filtered));
        display.drawTextEllipsized(0, top + (row - first) * lineHeight, width, filtered);
      }
      if (!count && rows) display.drawTextEllipsized(0, top, width, "No books loaded");
    } else if (!_ok) display.drawTextEllipsized(0, top, width, "Section unavailable");
    else {
      auto measure = [&](const char* line) {
        display.translateUTF8ToBlocks(filtered, line, sizeof(filtered));
        return display.getTextWidth(filtered);
      };
      const auto page = mesh::bible::readerPage(_text, _offset, width, rows, measure);
      _previous = page.previous;
      _next = page.next;
      uint16_t cursor = page.start;
      for (int i = 0; i < rows && cursor < _next; ++i) {
        cursor = mesh::bible::readerLine(_text, cursor, width, measure, label);
        display.translateUTF8ToBlocks(filtered, label, sizeof(filtered));
        display.drawTextEllipsized(0, top + i * lineHeight, width, filtered);
      }
    }
    return 1000;
  }
};
