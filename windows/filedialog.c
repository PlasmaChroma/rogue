/*
 * filedialog.c -- the standard Windows "Save As" dialog, for choosing
 * where the game is saved (the "Save file" option).
 */
#include <windows.h>
#include <commdlg.h>
#include <string.h>
#include "../console.h"

int
rogue_choose_save_file(char *path, int size)
{
    OPENFILENAMEA ofn;
    char buf[MAX_PATH * 4];
    char *p;

    strncpy(buf, path, sizeof buf - 1);
    buf[sizeof buf - 1] = '\0';
    for (p = buf; *p; p++)              /* the dialog wants backslashes */
        if (*p == '/')
            *p = '\\';
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = GetActiveWindow();  /* the game window: same thread */
    ofn.lpstrFilter = "Rogue saves (*.save)\0*.save\0All files (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = sizeof buf;
    ofn.lpstrTitle = "Choose where to save the game";
    ofn.lpstrDefExt = "save";
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameA(&ofn) || (int)strlen(buf) >= size)
        return 0;
    strcpy(path, buf);
    return 1;
}
