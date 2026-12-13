protocol RepresentableValue {
  associatedtype Storage
  static func decode(_ value: Storage) -> Self
}
struct Container<Value: RepresentableValue> {}
