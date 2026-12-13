@propertyWrapper
struct Counter {
    var wrappedValue: Int
    var projectedValue: Bool { wrappedValue > 0 }
    init(wrappedValue: Int) { self.wrappedValue = wrappedValue }
}
@propertyWrapper
struct Box<Value> {
    var wrappedValue: Value
    var projectedValue: [Value] { [wrappedValue] }
    init(wrappedValue: Value) { self.wrappedValue = wrappedValue }
}
@propertyWrapper
struct Plain {
    var wrappedValue: Double = 0
    init() {}
}
