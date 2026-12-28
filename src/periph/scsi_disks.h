#ifndef SCEMU_SCSI_DISKS_H
#define SCEMU_SCSI_DISKS_H

#include "periph/scsi.h"

namespace scemu::periph
{

/* Removable disk drives on SCSI, each a disk's target with the drive's own Inquiry and its medium taken out and put
 * in: the Sony SMO-C501, a 5.25-inch magneto-optical drive (Roland's MO-7), and a SyQuest cartridge drive.  Given to a
 * target with set_drive. */
extern const ScsiDrive SONY_SMO_C501;
extern const ScsiDrive SYQUEST;

}

#endif
