@propertyWrapper
struct D {
    var wrappedValue: Double
    var projectedValue: String { "" }
    init(wrappedValue: Double) { self.wrappedValue = wrappedValue }
}
@propertyWrapper
struct Auto {
    var wrappedValue: Int = 3
    var projectedValue: Int { 1 }
    init() {}
}
struct H {
    @D var d = 1
    @Auto var a
    @D var e: Double
    func f() {
        let x: String = d
        let y: String = $d
        let z: String = a
        let w: String = $a
        let v: String = _a
        let u: String = _e
    }
}
