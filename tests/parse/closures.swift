foo { $0 }
bar(1) { x in x } completion: { }
if f() { g() }
if x.contains(where: { $0 > 1 }) { }
guard let y = z.first(where: { $0.ok }) else { return }
for x in xs.filter { $0 > 1 } { }
guard case .t(let t) = v.first { $0 is T }!.b() else { return }
var w = 0 { didSet { print(w) } }
let c = { [weak self] (a: Int) async throws -> Int in a }
do { try f() } catch { }
let r = a
  .map { $0 }
  .filter { $0 > 0 }
