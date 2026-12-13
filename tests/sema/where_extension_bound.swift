// a type parameter's members in an extension: its own constraint's and what the extension's
// `where` adds (`Base: Collection`: `count`, not only Sequence's `count(where:)`)
struct Pair<Base: Sequence> {
  let base: Base
}
extension Pair where Base: Collection {
  func f() { _ = base.count.nothing }
}
