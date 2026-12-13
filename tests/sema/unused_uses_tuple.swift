// a tuple's element written is the tuple stored to (`t.0 = 1`, `t.x = 1`); a struct's member is not
struct S { var x = 1; var t = (1, 2) }
func f() {
  var tup = (1, 2)
  tup.0 = 3
  var named = (a: 1, b: 2)
  named.a = 1
  var kept = (1, 2)
  kept.0 = 3
  print(kept)
  var bumped = (1, 2)
  bumped.0 += 1
  var s = S()
  s.x = 1
  var inner = S()
  inner.t.0 = 5
}
