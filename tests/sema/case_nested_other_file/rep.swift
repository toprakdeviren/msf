// An enum case whose value is a type nested in another file's extension of the same type
// (`case large(LS)` in `extension Blob`): Blob.LS, as written where the case is; its members
// known (`l.storage.off`; not known, Foundation's `$0 - storage._offset` took Dispatch's `-`).
extension Blob {
  enum Rep {
    case large(LS)
    func size(_ s: Int) -> Int {
      switch self {
      case .large(let l): return l.storage.off + s
      }
    }
  }
}
