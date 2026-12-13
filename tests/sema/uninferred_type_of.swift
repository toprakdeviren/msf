// `type(of:)` of the standard library has a `Metatype` parameter only its result names: the call
// itself tells it, no `could not be inferred`.
func f(_ x: Int) { let d = type(of: x); _ = d }
class C { func g() { let e = type(of: self); _ = e } }
let n = 1
let t = type(of: n)
