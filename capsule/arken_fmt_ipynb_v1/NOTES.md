# arken_fmt_ipynb_v1

Jupyter notebooks (`ipynb`, media type `application/x-ipynb+json`, family `document`). The
capsule also registers `py` (`text/x-python`, family `code`), which is only written. No
third-party code. Nothing in a notebook is executed, fetched or rendered.

| route | kind | option |
| --- | --- | --- |
| `ipynb` -> `markdown` | transcoder (the id `markdown` belongs to the built-in formats) | `include_outputs` (default true) |
| `ipynb` -> `py` | transcoder | none |
| `ipynb` -> model `document` | decoder, so DOCX, PDF, HTML, TXT ... through their encoders | `include_outputs` (default true) |

## Read

- nbformat 4 (every minor version), 3 (worksheets, joined in order) and 2 (the same shape).
  Version 3 heading cells become `#` headings, `html` cells Markdown, `plaintext` cells raw.
- UTF-8 JSON, strict RFC 8259 plus the `NaN`, `Infinity` and `-Infinity` tokens Python writes; a
  byte order mark is accepted; the last of duplicate members wins, as in Python. The text is
  validated completely first, then walked without building a tree.
- Text may be a string or a list of strings. Lists are concatenated; version 2 lists, version 3
  lists saved without line breaks, and tracebacks are joined with line breaks (nbformat's rule).
- Line breaks become LF (a lone CR too, so each redraw of a progress bar is a line). Unpaired
  surrogates, U+FFFE and U+FFFF become U+FFFD. Control characters other than tab and LF are
  removed. Escape sequences (CSI, OSC, character sets) are removed from outputs. All counted.
- Language: `language_info.name`, else `kernelspec.language`, else a known kernel name, else (old
  versions) the first code cell's. A VS Code `languageId`, or the version 3 cell language,
  overrides it for one cell.
- Of each output the text is used: streams (consecutive pieces of one
  stream are joined, then cleaned; version 2 pieces stay apart),
  `text/markdown`, else `text/plain`, else `text/latex`; LaTeX also replaces IPython's
  `<IPython.core.display...>` placeholder. Tracebacks, or `name: value` when there is none.

## Written

- **Markdown**: Markdown cells verbatim apart from surrounding blank lines and the character
  rules above; code as fences labelled with the language; raw cells, streams, results and tracebacks as `text`
  fences; Markdown and LaTeX outputs verbatim. A fence is always longer than any backtick run it
  holds. A fence that a cell opens at column 0 and never closes is closed (counted), or the
  rest of the file would read as code.
- **Python**: percent format. `# %%`, `# %% [markdown]`, `# %% [raw]`. IPython-only syntax is
  commented out: `%` and `!` lines, `x = !cmd`, `x = %magic`, `obj?`, `?obj`, autocall `/`, `,`
  and `;`. A small scanner finds logical lines, so `%` inside a string, bracket or continuation is
  left alone. A magic that is the only body of a block becomes `pass  # %magic`. A cell magic
  comments its whole cell except `%%time`, `%%timeit`, `%%capture`, `%%prun`, `%%memit` and `%%px`,
  whose body is Python. Cells in another language are commented (counted).
  Text that would read as another cell marker (`# %%`, or `%% ` in commented text) is kept and counted.
- **Document**: an own Markdown reader with ATX and setext headings, paragraphs with hard breaks,
  nested lists, fenced and indented code, block quotes, thematic breaks, pipe tables, bold,
  italic, code spans (as text), links (inline, reference, autolink), images (alternative text
  only) and common entities. TeX (`$`, `$$`, `\begin{}`) and HTML stay as literal text, except `<br>`.

## Dropped, and counted in the report

Images, HTML, widget views, JSON and other rich representations; outputs left without text; unknown output
types; cell attachments (their `attachment:` references stay in the Markdown); saved widget
state; inline images, link reference definitions and list start numbers (document). Cell ids,
tags, execution counts and notebook metadata other than the language are not carried, and
collapsed or hidden cells are written like any other; these have no count.

## Rejected

`source_limit`, `invalid_encoding` (not UTF-8), `truncated`, `malformed_json` (also trailing data and merge
conflicts), `depth_limit` (256 levels), `not_notebook` (no `nbformat`), `unsupported_version` (1, or 5 and later),
`invalid_notebook`, `unsupported_cell`, `unsupported_language` (`py` from a notebook that is not Python),
`empty_notebook` (no text at all), `item_limit`, `model_limit`, `output_limit`, `allocation_failed`,
`invalid_options`.

Limits come from the registry: source and output bytes, model bytes (cell and output text; then
blocks, runs, table cells, link definitions and copied link targets) and items (cells, outputs and blocks, each).
Inside: quote depth 8, list depth 32 (the model shows 9), 1024 table columns, 256 open brackets, and paragraphs above
256 KiB stay one unformatted run (counted).

## Proof

Oracles: nbformat 5.11.1, nbconvert 7.18.0, jupytext 1.19.8, IPython 9.19.1, markdown-it-py 4.4.0. Corpus:
416 notebooks sampled from 18 public GitHub repositories (Python, R, Haskell, C++, C#, F#, Julia; versions 2, 3 and 4).

| check | result |
| --- | --- |
| converted to Markdown and document | 404 of 416 |
| rejected | 6 with no text, 2 empty files (nbformat also rejects them), 4 of nbformat's own invalid or future-version fixtures |
| Markdown without outputs equals nbconvert's, ignoring white space and fence lines | 393 of 398 comparable; the other 5 differ by design (raw cells are fenced; nbconvert renames attachments) |
| every text output found in order in the Markdown | 402 of 403; the other uses the undefined output type `unknown` (dropped and counted; nbconvert fails on it) |
| Python parses, where every cell parses in IPython | 291 of 291 |
| jupytext reads back the same cells | 283 equal, 37 differ only inside commented magic cells |
| document blocks equal markdown-it-py's (kind, text, bold, italic, link; cells without HTML, TeX or images; through the built-in Markdown writer) | 10252 of 10263 |

The 11 other blocks: `&hairsp;` stays literal, three links with percent-encoded parentheses, and seven
emphasis runs that the built-in Markdown writer emits in a form CommonMark does not read back
(for example `***a****b*`, or emphasis next to a no-break space).

The corpus led to these fixes: tabs kept in fenced code, no-break spaces and typographic
punctuation beside emphasis, and numeric character references.

The test executable covers exact results per variant, every rejection, truncation at every
prefix, 18000 seeded mutations (all clean under AddressSanitizer and UBSan, as were 5082 truncations and mutations of corpus files), limits at their boundaries, 48 hostile repeated constructs at 200 KB, and the
registry route of both samples.

Independent review: 180 notebooks from three repositories (171 fully converted; every cell source and
text output of the 172 that nbformat also reads found in order in the Markdown; all 166 IPython-valid notebooks parse as Python; jupytext
reads back the same cell types) and 75 hostile inputs (mostly 250 KB) under the sanitizers. It fixed blank stream
pieces that were dropped, escape sequences split between pieces, needless fence closing after fences in
list items, unbudgeted link definitions, uncounted cell markers and a report value cut inside a character.

In the assembled server `ConvertFormats.Registry` and `ConvertFormats.Stdio` pass with this capsule;
`docs/FORMATS.md` must be regenerated when it is merged.

## Known gaps

1. Images are not carried into documents: the document model has no picture block.
2. HTML in Markdown cells and HTML-only outputs (pandas tables) are not converted; a
   pandas table survives through its `text/plain` form.
3. Raw HTML left open by one Markdown cell can affect the next one in Markdown output.
4. Automagic (`ls` without `%`) cannot be told from Python and is written unchanged.
5. A pipe inside a code span does not split a table cell; GitHub splits it unless escaped.
