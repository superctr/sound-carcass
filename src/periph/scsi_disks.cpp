#include "periph/scsi_disks.h"

namespace scemu::periph
{

const ScsiDrive SONY_SMO_C501 = {
	0x01,
	{ 'S', 'O', 'N', 'Y', ' ', ' ', ' ', ' ', 'S', 'M', 'O', '-', 'C', '5', '0', '1', '-', '0', '0', ' ', ' ', ' ', ' ', ' ' },
	{ '1', '.', '0', '0' },
	nullptr,
	nullptr,
	0,
	0,
	nullptr,
	true,
};

const ScsiDrive SYQUEST = {
	0x01,
	{ 'S', 'y', 'Q', 'u', 'e', 's', 't', ' ', 'S', 'Q', '5', '5', '5', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ' },
	{ '1', '.', '0', '0' },
	nullptr,
	nullptr,
	0,
	0,
	nullptr,
	true,
};

}
