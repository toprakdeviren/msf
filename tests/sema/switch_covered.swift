// switches that cover all values (or have a default): only the one with @unknown default and a case left out is reported (swiftc's)
import Foundation
enum E { case a, b(Int), c(Bool, Int) }
indirect enum T { case leaf, node(T, T) }
enum G<X> { case one(X), two }
struct S {}
protocol P {}
func f(b: Bool, o: Int?, e: E, oe: E?, t: (Bool, E), i: Int, s: String, x: Any, g: G<Int>, tr: T, oo: Int??, cr: ComparisonResult) {
  switch e { case .a: break; case .b(let n): _ = n; case .c(let p, let q): _ = (p, q) }
  switch e { case .a, .b: break; default: break }
  switch e { case .a: break; case .b(1): break; case .b(_): break; case .c: break }
  switch e { case .a where i > 1: break; case .a: break; case .b, .c: break }
  switch e { case let .b(n) where n > 0: _ = n; case .b: break; case .a, .c: break }
  switch e { case .a: break; case _: break }
  switch e { case .a: break; case let other: _ = other }
  switch oe { case .some(.a): break; case .some(.b): break; case .some(.c): break; case .none: break }
  switch oe { case .a?: break; case .b?: break; case .c?: break; case nil: break }
  switch oe { case .none: break; case .some(let v): _ = v }
  switch o { case let n?: _ = n; case nil: break }
  switch o { case .some(0): break; case .some: break; case .none: break }
  switch o { case .none: break; default: break }
  switch oo { case .some(.some(let v)): _ = v; case .some(.none): break; case .none: break }
  switch b { case true: break; case false: break }
  switch t { case (true, .a): break; case (true, .b): break; case (true, .c): break; case (false, _): break }
  switch t { case (_, .a), (_, .b), (_, .c): break }
  switch i { case 0: break; default: break }
  switch i { case 0...5: break; case let n where n > 5: _ = n; default: break }
  switch s { case "a": break; default: break }
  switch x { case is Int: break; case let v as String: _ = v; default: break }
  switch g { case .one: break; case .two: break }
  switch g { case .one(let v): _ = v; case .two: break }
  switch tr { case .leaf: break; case .node(let l, let r): _ = (l, r) }
  switch cr { case .orderedAscending: break; case .orderedSame: break; case .orderedDescending: break }
  switch cr { case .orderedAscending: break; @unknown default: break }
  switch cr { case .orderedAscending, .orderedSame, .orderedDescending: break; @unknown default: break }
  switch (b, oe) { case (true, _): break; case (false, .some): break; case (false, .none): break }
  switch (o, b) { case (.some, true): break; case (.some, false): break; case (nil, _): break }
  switch e { case .a: break; case .b: break; case .c: break; }
  for case .b(let n) in [e] { _ = n }
  if case .a = e {}
  if case .some(.a) = oe {}
  guard case .b = e else { return }
}
