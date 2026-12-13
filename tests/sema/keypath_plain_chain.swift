struct Q { var q: Int = 0 }
struct S { var x: Int = 0; var o: Q? = nil; var a: [Q] = [] }
func test() {
  let a = \S.x!
  let b = \S.x?.y
  let c = \S.o?.q
  let d = \S.o!.q
  let e = \S.a.first?.q
  let f = \S.o?.q.self
}
