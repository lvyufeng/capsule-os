"""Apply once to an isolated phase11 source tree with gpt/ originals saved."""
from pathlib import Path
def update(path,pairs):
 p=Path('src/drivers/'+path)
 s=p.read_text()
 for a,b in pairs:
  assert s.count(a)==1,a
  s=s.replace(a,b)
 q=p.with_suffix('.stage')
 q.write_text(s)
 q.replace(p)
update('scsi/sd.c', [('set_disk_ro(sdkp->disk, 0);','set_disk_ro(sdkp->disk, 1);'),('set_disk_ro(sdkp->disk, sdkp->write_prot);','set_disk_ro(sdkp->disk, 1);'),('sd_revalidate_disk(gd);','gd->flags |= GENHD_FL_NO_PART;\n\tset_disk_ro(gd, 1);\n\tsd_revalidate_disk(gd);')])
a='static int ufshcd_queuecommand(struct Scsi_Host *host, struct scsi_cmnd *cmd)\n{'
update('ufs/core/ufshcd.c',[(a,a+'''
    /* Dedicated RAM diagnostic: deny all data-out and non-query commands. */
    if (cmd->sc_data_direction != DMA_TO_DEVICE &&
        cmd->sc_data_direction != DMA_BIDIRECTIONAL) {
        switch (cmd->cmnd[0]) {
        case TEST_UNIT_READY: case REQUEST_SENSE: case INQUIRY:
        case MODE_SENSE: case MODE_SENSE_10: case REPORT_LUNS:
        case READ_CAPACITY: case READ_6: case READ_10: case READ_12: case READ_16:
            goto allowed;
        case SERVICE_ACTION_IN_16:
            if ((cmd->cmnd[1] & 0x1f) == 0x10)
                goto allowed;
        }
    }
    cmd->result = DID_ERROR << 16;
    scsi_done(cmd);
    return 0;
allowed:
    ;''')])
