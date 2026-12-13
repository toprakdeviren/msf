// Regression contract test for former fixed limits (SC_MAX_ARGS=8, MAX_CALL_ARGS=32): a 33-field
// memberwise struct (`Big`), a 32-field struct (`Edge`), a 9-parameter function, and 16-element
// tuples now resolve without `cut` or `unknown … limit`.
struct Big {
  var f0 = 0
  var f1 = 1
  var f2 = 2
  var f3 = 3
  var f4 = 4
  var f5 = 5
  var f6 = 6
  var f7 = 7
  var f8 = 8
  var f9 = 9
  var f10 = 10
  var f11 = 11
  var f12 = 12
  var f13 = 13
  var f14 = 14
  var f15 = 15
  var f16 = 16
  var f17 = 17
  var f18 = 18
  var f19 = 19
  var f20 = 20
  var f21 = 21
  var f22 = 22
  var f23 = 23
  var f24 = 24
  var f25 = 25
  var f26 = 26
  var f27 = 27
  var f28 = 28
  var f29 = 29
  var f30 = 30
  var f31 = 31
  var f32 = 32
}
struct Edge {
  var f0 = 0
  var f1 = 1
  var f2 = 2
  var f3 = 3
  var f4 = 4
  var f5 = 5
  var f6 = 6
  var f7 = 7
  var f8 = 8
  var f9 = 9
  var f10 = 10
  var f11 = 11
  var f12 = 12
  var f13 = 13
  var f14 = 14
  var f15 = 15
  var f16 = 16
  var f17 = 17
  var f18 = 18
  var f19 = 19
  var f20 = 20
  var f21 = 21
  var f22 = 22
  var f23 = 23
  var f24 = 24
  var f25 = 25
  var f26 = 26
  var f27 = 27
  var f28 = 28
  var f29 = 29
  var f30 = 30
  var f31 = 31
  var computed: Int { f0 }
}
let big = Big()
let edge = Edge()
func f(a0: Int, a1: Int, a2: Int, a3: Int, a4: Int, a5: Int, a6: Int, a7: Int, a8: Int) -> Int { a0 }
let t = (0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15)
let w: (Int, Int, Int, Int, Int, Int, Int, Int, Int, Int, Int, Int, Int, Int, Int, Int)? = nil
