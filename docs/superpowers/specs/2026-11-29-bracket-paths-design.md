# Bracket paths (jsonfilter subset): design

Status: approach chosen by the user (2026-11-29, "Go with A").

## Why

Some ubus replies use keys that contain dots. usteer keys its client lists
by hostapd object name:

```json
{ "hostapd.phy1-ap0": { "aa:bb:cc:dd:ee:01": { "signal": -67 } } }
```

A path is split at every dot, so `hostapd.phy1-ap0.*.signal` looks for a key
`hostapd`, finds nothing and the value is skipped. No path can reach these
values today. OpenWrt users already solve the same problem on the command
line with jsonfilter's bracket form, `@["hostapd.phy1-ap0"][*].signal`.

## Goals

- Any key can be addressed, including keys with `.`, `[`, `]`, quotes or
  spaces.
- A path that works with `jsonfilter -e` on the reply also works as a
  `Path`, as long as it only selects keys, indexes and `*`.
- Every existing path keeps its meaning.

## Non-goals

- jsonfilter's unions (`[a,b]`), filters (`[@.x > 1]`), comparisons,
  `&&`/`||`, regular expressions and the `label = path` form. They are
  rejected with an error, never ignored.
- More than one `*` per path (unchanged here; later allowed, see
  `2026-11-29-multi-wildcard-design.md`).
- Negative array indexes (jsonfilter has none either).

## Approaches

- **A. jsonfilter subset in our own parser (chosen).** Keeps the current
  dot form and adds jsonfilter's `@`/`$` prefix, `["…"]`/`['…']` keys with
  jsonfilter's escapes, `[N]` and `[*]`.
- B. Brackets only (`["…"]` with `\"` and `\\`). Less code, but jsonfilter
  paths would need editing and two half-aligned styles would exist.
- C. Copy jsonpath's lexer, lemon grammar and matcher. Rejected: needs the
  lemon generator in collectd's build, json-c and a blobmsg-to-json-c
  conversion on every read, and brings the whole filter language.

## Syntax

```
path    = [ "@" | "$" ] first *( step )
first   = label | "*" | bracket          ; without a prefix
        | step                           ; with a prefix
step    = "." ( label | "*" ) | bracket
bracket = "[" ws ( "*" | index | string ) ws "]"
label   = 1*( any character except "." and "[" )
index   = 1*DIGIT
string  = "'" … "'" | DQUOTE … DQUOTE    ; jsonfilter escapes
```

- `@` or `$` counts as a prefix only when `.` or `[` follows it, so a key
  named `@foo` still works as before.
- Labels stay as lenient as today (`roam-state-machine`, `aa:bb:cc`), which
  jsonfilter's dot form is not; only `.` and `[` end a label. `]` alone is
  ordinary. A label that is exactly `*` is the wildcard.
- Strings: `\"`, `\'`, `\\`, `\a \b \e \f \n \r \t \v`, `\xFF`, `￿`
  (encoded as UTF-8), octal `\7`, `\77`, `\377`; any other escaped
  character stands for itself. At most 127 bytes after unescaping, as in
  jsonfilter. A string may not contain a NUL byte.
- Spaces are allowed just inside brackets, as jsonfilter's lexer skips them.
- Matching: a key step (a label or a string) matches a table key by name,
  and an array element when the key is all digits, as labels do today.
  `[N]` matches array element N only. This is a superset of jsonfilter,
  where a string never matches an array element.

## Errors

The parser reports what is wrong and where, and the plugin logs:

```
ubus plugin: query "ap1": invalid Path "[\"a\"": unterminated string at offset 1
```

Errors: empty key, unterminated string, invalid escape, string too long,
NUL in string, missing `]`, more than one `*` (dropped later), unsupported
bracket content (unions, filters, negative or too large indexes), trailing
characters.

## Structure

- `src/utils/ubus_path/ubus_path.c` and `.h` (collectd's layout for plugin
  helpers, like `src/utils/ovs/ovs.c`): parses a path string into steps
  (`key`, `index`, `any`), with no collectd or ubus dependencies.
- `src/ubus.c` keeps walking blobmsg replies and naming values; it uses the
  steps instead of strings split on dots. The default type instance is the
  last non-`*` step (an index as its decimal text).
- Build glue: `ubus_la_SOURCES` lists both files; `tools/gen-patch.sh` and
  `tools/host-collectd.sh` copy both; the Makefile unit, strict and style
  checks cover both.

## UCI

`list value '<path> <type> [<type_instance> [<plugin_instance>]]'` splits
on spaces, so a path written in UCI cannot contain spaces (a quoted key with
a space needs collectd.conf). Quotes in the path are passed through to
collectd.conf escaped, as today.

## Tests

- Unit: every syntax element, every error with its offset, the jsonfilter
  escapes, the 127-byte limit, old paths unchanged, and walks of a reply
  with dotted keys (`["hostapd.phy1-ap0"].*.signal`).
- Integration: a fake object whose reply has dotted keys, read through
  collectd.
- VM .2: an emulated `usteer` object returning the captured
  `connected_clients` reply, configured by UCI.

## Left to the builder

Function names, the error text wording, and how the step array is stored.
