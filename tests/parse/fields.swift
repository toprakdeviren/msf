// each child's field (`name:x` in swift/parser), written by `LX_FIELDS=1 lxdump -p`

func map<T: Equatable>(_ items: [T], by key: String = "") async throws -> [T] where T: Hashable {
    return items
}
struct Point: Hashable { var x: Int = 0; let y: Int }
extension Point: Sendable where Self: Copyable {}
enum Mode: Int { case on = 1, off }
typealias Pair<A> = (A, A)
for item in list where item.ok { process(item) }
while running { tick() }
if let value = cache[key] { use(value) } else if fallback { other() } else { none() }
guard ready else { return }
switch mode { case .on: break default: break }
let total = values.reduce(0) { sum, next in sum + next }
