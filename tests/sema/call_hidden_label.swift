// a label that begins with `_` names an API the interface files leave out: no "takes no arguments"
func span(_ buf: UnsafeRawBufferPointer) -> RawSpan { RawSpan(_unsafeBytes: buf) }
func n() {}
n(1)
