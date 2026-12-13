func use(box: Box) {
  hidden()                    // cannot find
  _ = secret                  // cannot find
  visible()
  _ = box.inner               // inaccessible: private
  box.peek()                  // inaccessible: fileprivate
  _ = box.count
  box.open()
}
