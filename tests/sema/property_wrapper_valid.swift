@propertyWrapper
struct Clamped<T: Comparable> {
    private var value: T
    let range: ClosedRange<T>
    init(wrappedValue: T, _ range: ClosedRange<T>) { self.range = range; self.value = min(max(range.lowerBound, wrappedValue), range.upperBound) }
    var wrappedValue: T {
        get { value }
        set { value = min(max(range.lowerBound, newValue), range.upperBound) }
    }
    var projectedValue: Self { self }
}
@propertyWrapper
final class Ref<A, B> {
    var wrappedValue: A
    var other: B
    var projectedValue: Ref<A, B> { self }
    init(wrappedValue: A, other: B) { self.wrappedValue = wrappedValue; self.other = other }
}
@propertyWrapper
struct Fn {
    var wrappedValue: (Int) -> Int
    var projectedValue: () -> Void { {} }
}
struct P {
    @Clamped(0...10) var x: Int = 5
    @Clamped(0...1) var y = 0.5
    @Ref(other: "s") var r: [Int] = []
    @Fn var f: (Int) -> Int = { $0 }
    var plain = 3
    mutating func g() {
        x += 1
        let a: Int = x
        let b: ClosedRange<Int> = $x.range
        let c = _x.wrappedValue + a
        let d: Double = y + 1
        let e: [Int] = r + [1]
        let h: String = $r.other
        let i: Int = f(1)
        $f()
        let j = $x.wrappedValue
        _ = (b, c, d, e, h, i, j)
        @Clamped(0...5) var local = 1
        local += 1
        let k: ClosedRange<Int> = $local.range
        _ = k
    }
}
func use(p: P, q: inout P) {
    let a: Int = p.x
    let b: ClosedRange<Int> = p.$x.range
    let c: Double = p.y
    let d: Clamped<Double> = p.$y
    let e = \P.$x
    let f: KeyPath<P, Clamped<Int>> = \P.$x
    let g: WritableKeyPath<P, Int> = \P.x
    q.x = 4
    _ = (a, b, c, d, e, f, g)
}
