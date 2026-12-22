# arken_fmt_vcard_v1

Contacts and calendars over the `data` model: an array with one flat object per contact or
calendar entry, so the rows bridge to tables. No third-party code.

| format | extensions | media type | family | read | write |
| --- | --- | --- | --- | --- | --- |
| `vcard` | `vcf`, `vcard` | `text/vcard` | contacts | 2.1, 3.0, 4.0 | 4.0, or 3.0 by option |
| `ical` | `ics`, `ical` | `text/calendar` | calendar | iCalendar 2.0 | iCalendar 2.0 |

## Content lines (shared)

- CRLF, LF, CR and CR CR LF line ends; UTF-8 with or without a mark, and UTF-16 with a mark.
- A line starting with a blank continues the previous one; the line end and that one blank are
  removed, in vCard 2.1 too (what its writers do, although the 2.1 text keeps the blank).
- Group prefixes, quoted parameter values, the bare parameters of 2.1 (`TEL;HOME;VOICE:`),
  RFC 6868 `^n ^^ ^'` in vCard 4.0 and iCalendar.
- Transfer encodings: quoted-printable (after a soft break the next line continues as it is; a leading
  blank there is content, not a fold), base64 (indented or not), 7bit, 8bit.
- `CHARSET`: UTF-8, ISO-8859-1, Windows-1252. Any other name is accepted only for ASCII content.
  Undeclared bytes that are not UTF-8 are read as Windows-1252 in vCard 2.1 (counted) and
  rejected elsewhere, unless `source_charset` says what they are.
- Text escapes `\n \, \; \: \\ \"`; URIs only `\, \; \:`. Other control characters are removed and
  counted (`control_characters_removed`).
- Output: CRLF, folded at 75 octets on character boundaries.

## Contact columns

`uid kind full_name family_name given_name additional_names name_prefix name_suffix sort_name
phonetic_given_name phonetic_middle_name phonetic_family_name nickname organization(_unit) title
role phone(_type _label) email(_type _label) address(_po_box _extended _street _city _region
_postal_code _country _type _label _formatted) url(_type _label) impp(_type _label)
social_profile(_type _label) birthday anniversary date(_label) gender(_identity) language(_type)
note categories related(_type _label) member geo time_zone calendar_url calendar_request_url
free_busy_url source_url photo_url logo_url sound_url key_url revision`

- Repeats are numbered: `phone`, `phone_type`, `phone_2`, `phone_2_type`. With `repeats=arrays`
  repeatable properties become arrays (of text, or of objects with `value` and the sub-columns).
- Types are lower case, comma-joined, preference first: `pref` (TYPE=pref or PREF=1) or `pref=N`.
  The redundant `internet` type of e-mail is removed; the 3.0 writer adds it again.
- Lists (`nickname`, `categories`, several additional names, prefixes, suffixes) are joined with
  `, `; organization units with `;`. An item that itself contains the separator is counted
  (`list_values_containing_commas`, `..._semicolons`); the arrays form keeps lists exact.
- Dates are timestamps; year-less and partial dates (`--02-03`, also Apple's
  `X-APPLE-OMIT-YEAR`) and free text stay text (`dates_kept_as_text`).
- `LABEL` (2.1, 3.0) and the 4.0 `LABEL` parameter become `address_formatted` of the address with
  the same types; `X-ABLabel` becomes `_label`. `X-AIM`, `X-SKYPE`, `X-JABBER`, ... become `impp`.
- Embedded `PHOTO`, `LOGO`, `SOUND`, `KEY` and other base64 properties are dropped and counted
  (`binary_properties_dropped`); links are kept as `photo_url` and so on. Dropped base64 is not
  validated. Nested `AGENT` cards are dropped (`nested_cards_dropped`).
- A missing VERSION is read as 3.0 (counted).

## Calendar columns

`component` (`event`, `todo`, `journal`), then `uid summary start(_time_zone) end(_time_zone)
due(_time_zone) duration location description status organizer(_name) attendee(_name _role _status
_type _rsvp) categories priority class transparency url geo recurrence_rule recurrence_dates(_time_zone)
exception_rule exception_dates(_time_zone) recurrence_id(_time_zone _range) completed percent_complete
comment contact resources related_to(_type) attachment(_type) image_url conference color sequence
created last_modified timestamp`

- Dates (`2026-01-31`), UTC times (`...Z`) and local times are distinct. TZID stays text in
  `_time_zone`; nothing is converted. `VTIMEZONE` is not evaluated
  (`time_zone_definitions_not_evaluated`).
- `RRULE` and `EXRULE` stay text (`recurrence_rules_not_expanded`). EXDATE and RDATE lines with
  one time zone share a column, comma-joined; periods are `start/end` or `start/duration`.
- Alarms (`alarms_dropped`), other components such as VFREEBUSY (`components_dropped`), calendar
  properties, unmapped properties and parameters are dropped, counted and named.
- Several VCALENDAR objects in one file are merged (`calendars_merged`).

## Options

| option | applies to | meaning |
| --- | --- | --- |
| `repeats` | reading | `numbered` (default) or `arrays` |
| `extensions` | reading | `drop` (default) or `keep`: unmapped `X-` text properties as columns named `X-...` (written back) |
| `lenient` | reading | skip malformed lines, keep malformed dates, durations and escapes as text, replace damaged UTF-8 with U+FFFD, accept bare VEVENT/VTODO/VJOURNAL; all counted |
| `source_charset` | reading | `auto`, `utf-8`, `iso-8859-1`, `windows-1252` for undeclared bytes |
| `vcard_version` | writing vCard | `4.0` (default) or `3.0` |
| `dtstamp` | writing iCalendar | DTSTAMP for entries without a `timestamp` |
| `calendar_name` | writing iCalendar | NAME and X-WR-CALNAME |

## Writing

- Input is an array of objects (or one object). Column names ignore case, blanks and hyphens;
  common aliases work (`first_name`, `company`, `mobile`, `zip`, `title`, `start_date`, `rrule`).
  Unknown columns are ignored, counted and named (`fields_ignored`, `ignored_field`).
- vCard: FN is derived from the name parts, organization, nickname, e-mail, phone, messaging
  address, URL or UID when missing (counted). Repeats of a single-valued property are dropped
  and counted. 3.0 has no property for `language` and the calendar links (counted).
- iCalendar: a missing UID is a version 8 UUID made of the SHA-256 of the row (identical rows get
  different ones by ordinal). DTSTAMP comes from `timestamp`, else `dtstamp`, else the start, due,
  modification, creation or completion time, else 1970-01-01; the clock is never read.
- UTC offsets are converted to UTC (`offsets_converted_to_utc`). A named zone is written as TZID
  **without** a VTIMEZONE definition, which RFC 5545 asks for; it is counted as
  `times_naming_a_zone_without_a_definition`. A local end without a zone takes the zone of the start.
- Status, class, numbers and coordinates outside their domain are dropped and counted
  (`invalid_values_dropped`). A name without an address is written as `invalid:nomail`.

## Rejections

`wrong_format`, `truncated`, `malformed_line`, `unexpected_content`, `mismatched_component`,
`unsupported_version` (vCalendar 1.0, other vCard versions), `unsupported_calendar_scale`,
`unsupported_charset`, `invalid_charset_data`, `invalid_utf8`, `invalid_utf16`,
`unsupported_encoding`, `invalid_quoted_printable`, `invalid_base64`, `invalid_date_time`,
`invalid_duration`, `no_entries`; writing: `unsupported_structure`, `no_contact_fields`,
`no_calendar_fields`, `missing_name`, `missing_start`, `mixed_date_types`,
`invalid_recurrence_rule`, `unknown_component`, `unrepresentable_text`. A file cut exactly between
two cards is a shorter valid file.

## Limits

Registry source, output, model and item limits; per file: 32 levels of nesting, 100,000 properties
per entry, 100,000 nicknames, categories or resources per entry, 64 parameters per property, 1,024 parameter values per property, 100,000 parts per value.
Exceeding one gives `source_limit`, `output_limit`, `model_limit`, `item_limit`, `nesting_limit`,
`parameter_limit` or `value_limit`.

## Evidence

Tests (`Fmt.vcard.vcard_tests`, over 84,000 checks): exact columns and exact output for every version,
every rejection above, every truncation point and 6,000 seeded mutations of each sample (read,
written both ways, read again), limits at their boundary, registry routes. The same tests and the
corpus below also ran clean under AddressSanitizer and UBSan.

Oracles: Python `icalendar` 7.3.3 and `vobject` 0.9.13 (test tools only).

Corpus: 710 distinct `.ics` and `.vcf` files from the public repositories of ez-vcard, ical4j, libical,
icalendar, ical.js, node-ical, golang-ical, khal, Radicale, vobject (Python and PHP), Nextcloud
and three smaller ones (Outlook, Apple, Android, Lotus Notes, BlackBerry, Evolution, Gmail exports);
zone definition files excluded, nothing committed.

| | read | entries | rejected |
| --- | --- | --- | --- |
| `.ics` | 412 | 4,646 | 247: 125 without a VCALENDAR (server fragments, parser fixtures), 71 without entries, 51 damaged or out of profile |
| `.vcf` | 49 | 64 | 2: damaged UTF-8 (read with `lenient`), version `1.1.4` |

With `lenient`, 504 and 50 files are read.

- Reading, against the oracles (89,057 field comparisons): 442 differences. 430 follow two
  conventions: `\"` is read as `"` here, and a date without `VALUE=DATE` is a date here but midnight
  there (292). The other 12 were inspected: `http\://` left escaped by vobject, escaped or
  damaged recurrence rules, a quoted-printable value icalendar does not decode, a trailing
  comma, a duplicated property and an empty CLASS. 7 files are rejected by the oracle.
- Writing, read by the oracles: 374 calendars (4,468 entries) and 47 contact files in 4.0 and in
  3.0: 86,545 comparisons, no difference.
- Files re-serialised by the oracles read back as the same rows, apart from the conventions
  above, the order of rule parts and of properties, and `PT24H` written as `P1D`.
- 38 readable calendars were not written: 35 have an event without a start, 2 an invalid rule, 1 mixes dates and times.
  2 contact files were not written: one has no known property, one no usable name.
- Worst cases at 60 MB (folds, soft breaks, separators, parameters, invalid bytes) take under 3 seconds.

The corpus led to: dates written `20131210Z`, blanks and escaped semicolons inside rules, blanks
around zone names, bare components and repair of damaged UTF-8 under `lenient`.

## Known gaps, by weight

1. No VTIMEZONE is written (there is no time zone database here), so consumers must know the zone name.
2. Recurrences are not expanded and local times are not converted to UTC.
3. vCalendar 1.0 (`.vcs`), jCal, jCard, xCal and xCard are not read.
4. VFREEBUSY, VAVAILABILITY and alarms have no columns.
5. Attendee delegation, language and alternate-representation parameters are dropped.
6. Character sets beyond the three named (Shift_JIS, GBK, KOI8-R in old phone exports) are rejected.
7. One event without a start fails the whole output file.
