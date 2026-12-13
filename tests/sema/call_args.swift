// Call argument mismatches: order, parameterless, labeled with default, multiple missing, unlabeled (#2)
func h(v: Int, w: Int) {}
h(w: 1, v: 2)
func n() {}
n(1)
func m(x: Int, y: Int = 0, p: Int?) {}
m(x: 1, z: 2, p: nil)
m()
func g(_ a: Int, _ b: Int) -> Int { a }
let z = g(1)
