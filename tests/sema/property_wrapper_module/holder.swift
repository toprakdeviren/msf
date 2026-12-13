struct Holder {
    @Counter var count = 1
    @Box var name: String
    @Box<Int> var number = 2
    @available(macOS 10.15, *) @Counter var late = 3
    @Plain var plain
}
