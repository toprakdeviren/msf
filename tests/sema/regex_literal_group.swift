// A regex literal's group: only a '(' that no `\` escapes and no character class holds. A
// regex without one is a Regex<Substring>; with one, a Regex of a tuple, bare or extended, on
// one line or several.
let escaped: Int = #/\(a\)/#
let inClass: Int = #/[(]a/#
let nestedClass: Int = #/[[(]]a/#
let bareEscaped: Int = /\(a/
let bareClass: Int = /[(]/
let multiLine: Int = #/
  x[(]
/#
let grouped: Int = #/(a)b/#
let afterClass: Int = #/[(]a(b)/#
let bareGrouped: Int = /a(b)/
let bareAfterEscape: Int = /\\(a)/
let multiGrouped: Int = #/
  x
  (y)
/#
