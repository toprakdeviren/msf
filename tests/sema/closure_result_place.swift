// a closure's result: its place's type first, then its body's value converts to it
class C { func c() { let f: () -> Self = { return C() }; _ = f } }
let h: (Int) -> String = { x in x }
class D { func d() { let g: () -> Self = { self }; _ = g } }
let ok: (Int) -> Int = { x in x + 1 }
let ok2 = [1, 2].map { x in return x * 2 }
