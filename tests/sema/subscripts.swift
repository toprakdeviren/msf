let a = [1, 2, 3]
let x = a[0]
let s = a[0..<2]
let d = ["a": 1]
let v = d["a"]
let str = "abc"
let ch = str[str.startIndex]
struct M { subscript(i: Int) -> String { "" }; subscript(at i: Int) -> Double { 0 } }
let m = M()
let p = m[1]
let q = m[at: 1]
struct P<Base: Collection> {
  let base: Base
  struct Index { var first: Base.Index }
  func at(_ position: Index) -> Base.Element { base[position.first] }
  func at2(_ i: Base.Index) -> Base.Element { return base[i] }
}
let bad: String = a[0]
let bad2: Int = m[1]
