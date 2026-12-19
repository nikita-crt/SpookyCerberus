#pragma once
// The launcher's History page: the story of Rengoku II: The Stairway to
// H.E.A.V.E.N. (from "Rengoku II: The Stairway to H.E.A.V.E.N.: desarrollo,
// narrativa y recepción crítica", Spooky Cerberus's own research), in chapters.
//
// A paragraph is plain text, except:
//   "> ..."   a quotation           "- ..."   a list item
//   "# ..."   a small heading       "@dates" / "@purgatory" / "@controls" / "@scores" / "@sequel"   a table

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
// "@dates", "@purgatory", "@controls", "@scores", "@sequel"; null when unknown.
const HistoryTable *history_table(const char *name);

}  // namespace spookycerberus
