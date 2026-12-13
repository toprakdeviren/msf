struct Inner { var q: Int; var r: [Int] }
struct Box<T> { var item: T }
struct S { var o: Inner?; var a: [Int]; var d: [String: Int]; var t: (Int, String) }
func test(_ s: S, _ b: Box<Int>) {
  let a: String = s[keyPath: \S.o?.q]
  let c: String = s[keyPath: \S.o!.q]
  let d: String = s[keyPath: \S.a[0]]
  let e: String = s[keyPath: \S.d["k"]]
  let f: String = s[keyPath: \S.t.1.count]
  let g: String = s[keyPath: \S.self]
  let h: String = b[keyPath: \Box<Int>.item]
  let i: String = s[keyPath: \.a.count]
  let j: String = s[keyPath: \S.o?.r.count]
}
