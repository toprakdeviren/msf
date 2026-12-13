// A regex literal with no capture is a Regex<Substring> (`literal Regex "Regex" of "Substring"`);
// with a capture, a Regex of a tuple (tests/sema/regex_literal_capture), through a variable too.
let r = #/a+/#
let n: Int = r
let s = #/(a)b/#
let m: Int = s
