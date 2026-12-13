import Foundation

protocol BaseP {}
protocol SubP: BaseP {}

class BaseC {
  init() {}
}

class SubC: BaseC {
  override init() {}
  init(v: Int) { super.init() }
}

class SibC: BaseC {
  override init() {}
}

let attributes: [FileAttributeKey: Any] = [
  .size: NSNumber(value: 42)
]

func checkConversions(
  _ subP: (any SubP)?,
  _ baseP: (any BaseP)?,
  _ subOpt: SubC?,
  _ sibOpt: SibC?,
  _ bytes: [UInt8]
) {
  let d: [String: Any] = ["b": Data(bytes)]
  let p = subP ?? baseP
  let c = subOpt ?? sibOpt
  _ = (d, p, c)
}
