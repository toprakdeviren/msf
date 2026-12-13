// Static member lookup on a bare generic metatype (`Box.pick(b, $0)`) opens the bare generic
// type parameters via `bare_generic` in `member_step`, so `extension P where Item == Int`
// resolves `Box.Item` to the opened variable instead of rigid `TYPE_NOMINAL("T")`.
// swiftc -typecheck: 0 errors (`box` is `Box<Int>`).

protocol OnlyStr {}
extension String: OnlyStr {}

protocol P {
    associatedtype Item
}
struct Box<T>: P {
    typealias Item = T
}
extension Box where T == Double {
    static func pick<U: OnlyStr>(_ b: Box<T>, _ u: U) -> Int { 0 }
}
extension P where Item == Int {
    static func pick<V: BinaryInteger>(_ b: Self, _ v: V) -> Int { 1 }
}
func withBox<T>(_ body: (Box<T>) -> [Int]) -> Box<T> { Box<T>() }

func test() {
    let box = withBox { b in
        [1].map { Box.pick(b, $0) }
    }
    let _: Box<Int> = box
}
