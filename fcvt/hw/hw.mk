VSRC+=$(FCVT_DIR)/hw/src/fcvt.v \
$(LIB_VSRC)

# integer conversions of the float format: <fmt>_to_i32 and _to_ui32, i32_ and ui32_to_<fmt>;
# level 2, as level 1 has only a few hundred vectors per conversion
TF_OPS=i32_to ui32_to to_i32 to_ui32
TF_LEVEL=2
# formats whose bias is at least 32, so that every 32-bit integer is in range
TF_FMTS_OK=f32 f64
