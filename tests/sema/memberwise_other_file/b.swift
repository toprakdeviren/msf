// `self.init(v:)` in an extension of a type of another file: its memberwise initializer
extension NumConfig.Sign: Codable {
  public init(from decoder: any Decoder) throws { self.init(v: 0) }
  public func encode(to encoder: any Encoder) throws {}
}
extension CurConfig.Sign: Codable {
  public init(from decoder: any Decoder) throws { self.init(v: 0, acc: true) }
  public func encode(to encoder: any Encoder) throws {}
}
