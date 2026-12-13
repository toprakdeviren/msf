protocol BaseP {}
protocol SubP: BaseP {}

class BaseC {
  init() {}
}

class SubC: BaseC {
  override init() {}
  init(v: Int) { super.init() }
  init(v: Double) { super.init() }
}

class SibC: BaseC {
  override init() {}
}

struct Key: Hashable {}

func takeBase(_ x: BaseC) {}
func sameType<T>(_ a: T, _ b: T) -> T { a }

func checkValid(
  _ flag: Bool,
  _ subP: (any SubP)?,
  _ baseP: (any BaseP)?,
  _ subOpt: SubC?,
  _ baseOpt: BaseC?,
  _ sibOpt: SibC?,
  _ baseNode: BaseC
) {
  let d1: [Key: Any] = [Key(): SubC(v: 1)]
  let d2: [String: BaseC] = ["s": SubC(v: 1)]
  let a1: Any = SubC(v: 1)
  let c1: BaseC = SubC(v: 1)
  let p2: (any BaseP)? = subP ?? baseP
  let c3: BaseC? = subOpt ?? baseOpt
  let c4: BaseC? = subOpt ?? sibOpt
  let c5: BaseC = sameType(SubC(), SibC())
  takeBase(flag ? baseNode : SubC())
  takeBase(flag ? SubC() : baseNode)
  _ = (d1, d2, a1, c1, p2, c3, c4, c5)
}

func checkInvalid(_ bad: String) {
  _ = sameType(SubC(), bad)
}
