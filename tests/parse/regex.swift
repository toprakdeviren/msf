let a = /a[bc]\/d/.firstMatch(in: s)
let b = x / y / z
let c = reduce(1, /)
let d = [!/a/, -/b/]
let e = #/
  (\d+) - (\w+)
  /#
if let m = try /(?<n>\d+)/.wholeMatch(in: s) { print(m.n) }
// `##/` read again with the parser's mark on its '/': still two '#', so only `/##` closes it
let r = /##/.a/##/{//##
// a regex is pieces: groups, alternatives, repeats; a capture has its `)` when it is closed
let g = /(?<n>a|b)(c)?(?:d)/
let h = #/(a/#
