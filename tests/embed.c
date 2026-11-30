#include <tcl.h>

extern int Tarchive_Init(Tcl_Interp *interp);

static int init(Tcl_Interp *interp)
{
    if (Tcl_Init(interp) != TCL_OK) return TCL_ERROR;
    return Tarchive_Init(interp);
}

int main(int argc, char **argv)
{
#if TCL_MAJOR_VERSION >= 9 && !defined(_WIN32)
    TclZipfs_AppHook(&argc, &argv);
#endif
    Tcl_Main(argc, argv, init);
    return 0;
}
