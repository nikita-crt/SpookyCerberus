#pragma once
// The launcher's History page: the story of LEGO Harry Potter: Years 1-4 and its
// PSP version, in chapters (a first version: what is well known or on the disc).
//
// A paragraph is plain text, except:
//   "> ..."   a quotation           "- ..."   a list item
//   "# ..."   a small heading       "@versions" / "@disc"   a table

#include <vector>

namespace spookycerberus {

struct HistoryChapter {
    const char *title;
    std::vector<const char *> paragraphs;
};

const std::vector<HistoryChapter> &history_chapters();

struct HistoryTable {
    std::vector<const char *> header;
    std::vector<std::vector<const char *>> rows;
};
// "@versions", "@disc"; null when unknown.
const HistoryTable *history_table(const char *name);

}  // namespace spookycerberus
