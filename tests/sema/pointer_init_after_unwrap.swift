struct Path {
    init(platformString: UnsafePointer<Int8>) {}

    init(platformString: [Int8]) {
        self = platformString.withUnsafeBufferPointer {
            Path(platformString: $0.baseAddress!)
        }
    }
}
