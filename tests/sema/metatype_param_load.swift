// `load<T>(as type: T.Type) -> T`: T, a name of no type in `T.Type`, the call's parameter; the
// value's type is UInt32, not what its uses would make it.
func t(_ p: UnsafeRawPointer) -> UInt32 { let w = p.load(as: UInt32.self); return w }
func u(_ p: UnsafeRawPointer) -> UInt32 { let w = p.load(as: UInt32.self); let x = w >> 2; return x }
