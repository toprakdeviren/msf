let a = 1, b = 2
let m = min(x: 1, y: 2)
let s = min(x: a, y: b)
func one(x: Int) {}
func one(x: Int, y: Int) {}
one(z: 1)
func two(_ x: Int, _ y: Int) {}
func two(_ x: Int, _ y: Int, _ z: Int) {}
two(x: 1, y: 2)
func same(a: Int, b: Int) {}
func same(c: Int, d: Int) {}
same(x: 1, y: 2)
