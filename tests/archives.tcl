lappend auto_path [lindex $argv 0]
package require -exact tarchive 0.1.0

proc check {condition message} {
    if {![uplevel 1 [list expr $condition]]} {error $message}
}

set result [tarchive::entries example.tar.gz]
check {[llength $result] == 7} "missing archive entries"
set data [lindex $result 1]
check {[dict get $data path] eq "bundle/data.bin" && [dict get $data type] eq "file"} "invalid file header"
check {[dict get $data size] == 512000 && [dict get $data mtime] == 1700000000} "invalid file metadata"
check {[dict get $data mode] == [scan 751 %o]} "invalid file permissions"
check {[dict get [lindex $result 5] target] eq "bundle/data.bin"} "invalid hard link target"
check {[dict get [lindex $result 6] type] eq "symlink"} "invalid symbolic link"

set mappings {}
proc observe {prefix source destination} {lappend ::mappings [list $prefix $source $destination]}
check {[tarchive::extract -stripcomponents 1 -keeptoplevel true -onentry [list observe entry] \
            -- example.tar.gz out] eq ""} "unexpected command result"
check {[llength $mappings] == 6 && [lindex $mappings 0] eq {entry bundle/data.bin out/data.bin}} "invalid entry notifications"
tarchive::extract example.tar.gz plain
tarchive::extract -stripcomponents 1 example.tar.gz stripped
tarchive::extract -stripcomponents 1 -- -example.zip zip-output
check {[dict get [lindex [tarchive::entries -- -example.zip] 0] path] eq "bundle/item.txt"} "invalid ZIP header"
foreach input {bad.tar bad-link.tar} {
    check {[catch {tarchive::extract $input bad-output} message opts]} "unsafe archive path accepted"
    check {[dict get $opts -errorcode] eq {TARCHIVE PATH}} "unexpected path error"
}
proc stop {args} {return -code error -errorcode {CALLBACK STOP} "cancelled"}
check {[catch {tarchive::extract -onentry stop example.tar.gz stopped} message opts]} "callback error lost"
check {$message eq "cancelled" && [dict get $opts -errorcode] eq {CALLBACK STOP}} "invalid callback error"
check {[catch {tarchive::entries nonexistent} message opts]} "missing input accepted"
check {[dict get $opts -errorcode] eq {TARCHIVE READ} && [string match {*Failed to open 'nonexistent'*} $message]} "unexpected read error"
check {[catch {tarchive::extract -stripcomponents -1 example.tar.gz out}]} "negative strip count accepted"

if {[llength [info commands zipfs]]} {
    set mount [zipfs root]input
    zipfs mount [file join [pwd] -example.zip] $mount
    try {
        check {[catch {tarchive::entries $mount/bundle/item.txt} message opts]} "unexpected virtual archive"
        check {[dict get $opts -errorcode] eq {TARCHIVE PATH}} "invalid virtual archive diagnostic"
        check {[catch {tarchive::extract example.tar.gz $mount} message opts]} "unexpected virtual destination"
        check {[dict get $opts -errorcode] eq {TARCHIVE PATH}} "invalid virtual destination diagnostic"
    } finally {zipfs unmount $mount}
}
