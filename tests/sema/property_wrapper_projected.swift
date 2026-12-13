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

struct Holder {
    @Counter var count = 1
    @Box var name: String = ""
    @Box var size: Int = 0
    @Box<Double> var ratio: Double = 0

    func inside() {
        let a: String = $count
        let b: String = count
        let c: String = _count
        let d: String = self.$name
        let e: String = _name
        let f: String = $size
        let g: String = _size
        let h: String = _ratio
        let i: String = $ratio
    }
}

struct Generic<T> {
    @Box var item: T
    func inside() {
        let a: String = $item
        let b: String = _item
    }
}

func outside(_ holder: Holder, _ generic: Generic<Int>) {
    let a: String = holder.$count
    let b: String = holder.count
    let c: String = holder.$name
    let d: String = holder.$size
    let e: String = holder.$ratio
    let f: String = generic.$item
}
