// Extension access level cannot exceed the extended type's; single-element labeled tuple
struct S {}
public extension S {}
class C {}
private struct P {}
extension P { public func f() {} }
fileprivate extension S {}
public struct Q {}
public extension Q {}
enum E {}
public extension E {}
let r = (x: 1)
let s = (x: 1, y: 2)
let q = (1)
func gg(_ a: Int) {}
let z: () = gg((1))
