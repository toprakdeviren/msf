// A case pattern's unlabeled arguments take labeled parameters, under `let` and inside a tuple
// pattern too (`call … unlabeled CaseLabel within BindingPattern, Tuple, …`); outside a
// pattern a missing label is still reported.
enum E { case rect(w: Int, h: Int); case hp(host: String, port: Int) }
func f(_ e: E) -> Int { switch e { case let .rect(w, h): return w + h; default: return 0 } }
func g(_ a: E, _ b: E) -> Bool { switch (a, b) { case (.hp(let h1, let p1), .hp(let h2, let p2)): return h1 == h2 && p1 == p2; default: return false } }
let bad = E.rect(1, 2)
