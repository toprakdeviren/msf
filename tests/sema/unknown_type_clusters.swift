struct ZoneEntry {
  var kind: Int
  var name: String
}

final class ZoneIndex {
  var entries = [ZoneEntry]()
  var tags = Set<String>()
  var map = [Int: String]()
}

func useIndex(_ idx: ZoneIndex) -> Int {
  var open = 0
  for e in idx.entries {
    if e.kind == 1 {
      open += e.name.count
    }
  }
  return open
}

func takeOpt<R>(_ body: () -> R?) -> R? {
  body()
}

func multiReturnClosure(_ flag: Bool) -> ZoneEntry? {
  takeOpt {
    if flag {
      return nil
    }
    return ZoneEntry(kind: 1, name: "ok")
  }
}

struct Outer<Base: Collection> where Base.Element: Collection {
  let base: Base
}

extension Outer {
  struct Cursor {
    var owner: Outer
    init(_ owner: Outer) {
      self.owner = owner
    }
    func firstInnerStart() -> Base.Element.Index? {
      owner.base.isEmpty ? nil : owner.base[owner.base.startIndex].startIndex
    }
  }
}
