$! tools/buildno.com - create the generated banner header when it is
$! missing: the core's cs.c includes "buildno.h" (the startup banner's
$! build number); on the development tree the number is maintained by
$! tools/buildno.sh against build.count - the VAX gets a valid
$! placeholder on demand (the MMS rule [.src]buildno.h calls this
$! when the header is missing; an existing header is never touched).
$ IF F$SEARCH("[.src]buildno.h") .NES. "" THEN EXIT
$ OPEN/WRITE o [.src]buildno.h
$ WRITE o "#define CS_BUILDNO 1"
$ CLOSE o
$ EXIT
