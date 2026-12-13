struct Box {}

func check(_ x: Int, _ b: Box) {
    switch x {
    case b[0]:
        break
    default:
        break
    }
}
