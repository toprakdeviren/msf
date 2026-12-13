extension Container where Value.Storage == Int {
  func decoded(_ value: Int) -> Value { Value.decode(value) }
}
