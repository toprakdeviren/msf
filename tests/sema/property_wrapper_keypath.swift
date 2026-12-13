@propertyWrapper
struct Counter {
    var wrappedValue: Int
    var projectedValue: Bool { wrappedValue > 0 }
    init(wrappedValue: Int) { self.wrappedValue = wrappedValue }
}
@propertyWrapper
struct Settable<Value> {
    var wrappedValue: Value
    var projectedValue: Value { get { wrappedValue } set { wrappedValue = newValue } }
    init(wrappedValue: Value) { self.wrappedValue = wrappedValue }
}
struct Holder {
    @Counter var count = 1
    @Settable var name: String = ""
}
func paths(_ holder: Holder) {
    let a: String = holder[keyPath: \Holder.$count]
    let b: String = holder[keyPath: \Holder.count]
    let c: String = holder[keyPath: \Holder.$name]
    let d: String = holder[keyPath: \.$count]
    let e: KeyPath<Holder, Int> = \.$count
    let f: KeyPath<Holder, Bool> = \.$count
    let g: WritableKeyPath<Holder, String> = \.$name
    let h: KeyPath<Holder, Int> = \.$name
}
