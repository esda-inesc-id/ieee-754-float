# the TSMC 65 nm GP library directory (ARM sc-adv10 standard cells, Liberty files), from the
# environment
if {![info exists ::env(TSMC65_DIR)]} {
  puts "ERROR: TSMC65_DIR is not set: export it as the directory of the TSMC 65 nm GP Liberty files"
  exit 1
}
set LIBDIR $::env(TSMC65_DIR)

set_db lib_search_path [list $LIBDIR]

# regular-Vt cells, typical corner (1.0 V, 25 C)
set_db library [list scadv10_cln65gp_rvt_tt_1p0v_25c.lib]
