@propertyWrapper
struct Box<T> {
    var wrappedValue: T
    var projectedValue: Box<T> { self }
    init(wrappedValue: T) { self.wrappedValue = wrappedValue }
}
@propertyWrapper
struct Plain {
    var wrappedValue: Int = 0
    init() {}
    init(wrappedValue: Int) { self.wrappedValue = wrappedValue }
}
// Composed wrappers: the outer one's argument is the inner wrapper, not the value (its twins
// are not known by the value's type)
struct Comp {
    @Box @Plain var c = 1
    func inside() { let _: Box<Plain> = _c }
}
func use(comp: Comp) {
    let _: Box<Plain> = comp.$c
    let _: Int = comp.c
}
