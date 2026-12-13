struct MyOpts: OptionSet {
  let rawValue: Int
  static let caseInsensitive = MyOpts(rawValue: 1)
  static let anchors = MyOpts(rawValue: 2)
}

func checkWhereAndBranches(_ mask: Int) {
  var out: [UInt8] = []
  out.append(contentsOf: [0xEF, 0xBF, 0xBD])
  out.append(contentsOf: ["bad"])

  let o1: MyOpts = (mask & 1 != 0) ? [.caseInsensitive] : []
  let o2: MyOpts = (mask & 1 != 0) ? [] : [.caseInsensitive, .anchors]
  let o3: MyOpts? = (mask & 1 != 0) ? [.caseInsensitive] : nil
  _ = (o1, o2, o3)
}
