// A regex literal's output type: the regex itself first, then one element for each capture, in the
// order they open (a named one labeled); one inside a repeat that may take no time, or an
// alternative, is an optional. A non-capturing group (`(?:…)`, `(?i)`) adds none.
let one: Int = #/(a)b/#
let none: Int = #/(?:a)b/#
let flags: Int = #/(?i)ab/#
let repeated: Int = #/(a){2}/#
let counted: Int = #/(a)+/#
let named: Int = /(?<n>a)(b)/
let namedQuote: Int = #/(?'n'a)/#
let namedP: Int = #/(?P<n>a)/#
let maybe: Int = #/(a)?b/#
let star: Int = #/(a)*/#
let zero: Int = #/(a){0,2}/#
let lazy: Int = #/(a)??/#
let alternative: Int = #/(a)|(b)/#
let grouped: Int = #/(?:(a)|b)/#
let inner: Int = #/((a)b)/#
let innerMaybe: Int = #/((a)b)?/#
let innerAlternative: Int = #/((a)|b)/#
let classed: Int = #/[(](a)\(/#
let multiLine: Int = #/
  (a)  # x
  (b)?
/#
