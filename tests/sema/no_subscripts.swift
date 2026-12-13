import Foundation
struct C: RandomAccessCollection { var startIndex: Int { 0 }; var endIndex: Int { 1 }; subscript(i: Int) -> Int { i } }
let c = C()
let a = c[0]; let b = c[0..<1]
class B { subscript(i: Int) -> Int { i } }
class D: B {}
let d = D()[0]
let s = "abc"; let ch = s[s.startIndex]
let o: [Int]? = [1]; let e = o?[0]
func g<T: Collection>(_ t: T, _ i: T.Index) -> T.Element { t[i] }
let data = Data(); let byte = data[0]
let m = ["a": 1]; let v = m["a"]
struct P { var x = [1] }
let p = P(); let q = p.x[0]
@dynamicMemberLookup struct Dyn { subscript(dynamicMember k: String) -> Int { 0 } }
protocol HasSub {}
extension HasSub { subscript(i: Int) -> Int { i } }
struct HS: HasSub {}
let hs = HS()[0]
let t = (1, 2); let n = NSArray()[0]
let y1 = 5[0]
struct S0 { var a = 1 }
let y2 = S0()[0]
let y3 = S0()[keyPath: \S0.a]
