// A type nested in an extension, in its own file (`extension Data { struct LargeSlice }`).
public struct Blob { var n = 0 }
extension Blob { struct LS { var storage: Store; var count: Int = 0 } }
