struct S { var x: Int = 1; var y: Int = 2 }
func f(_ a: [KeyPath<S, Int>]) {}
func g(_ a: [PartialKeyPath<S>]) {}
func i(_ a: [(S) -> Int]) {}
let a1 = [\.x]
let a2 = [\.x, \.y]
let a3: [KeyPath<S, Int>] = [\.x]
f([\.x])
f([\.x, \.y])
g([\.x])
i([\.x])
var v: [KeyPath<S, Int>] = []
v = [\.x]
v.append(\.x)
let d = ["a": \.x]
let e: [String: KeyPath<S, Int>] = ["a": \.x]
let t = (\.x, 1)
let u: (KeyPath<S, Int>, Int) = (\.x, 1)
let w: [KeyPath<S, Int>]? = [\.x]
func r() -> [KeyPath<S, Int>] { [\.x] }
