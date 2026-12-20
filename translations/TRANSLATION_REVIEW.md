# Translation review

The catalogues were updated from the current source, including literal messages
used in asynchronous callbacks and helper functions. Existing completed
translations were retained. New translations were produced automatically, with
some reused from matching established strings. They need review by speakers of
each language, especially radio terminology, award rules and safety messages.

The traditional Chinese text was generated from simplified Chinese with a
local conversion. English uses the original source text where no existing
English correction was present. A missing translation falls back to the source
language in Qt.

Before shipping future changes, run `lupdate` as described in CMakeLists.txt
and check each catalogue with `lrelease -fail-on-invalid -fail-on-unfinished`.
The build's `src/core/TranslationAnchors.cpp` provides extraction anchors for
messages that Qt's scanner cannot associate with their runtime context.
