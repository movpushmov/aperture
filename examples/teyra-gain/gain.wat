(module
  (import "aperture" "parameter_f32"
    (func $parameter (param i32) (result f32)))
  (func (export "process_channel") (param $value f32) (result f32)
    local.get $value
    i32.const 0
    call $parameter
    f32.mul))
