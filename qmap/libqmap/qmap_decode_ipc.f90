module qmap_decode_ipc
  implicit none

  ! Keep row dimensions in sync with qmap/decode_ipc.h.
  integer, parameter :: max_decode_rows = 200
  integer, parameter :: decode_row_length = 80
  integer, parameter :: live_cq_row_length = 8

  integer ndecodes,ncand2,nQDecoderDone,nWDecoderBusy
  integer nWTransmitting,kHzRequested
  integer ndropped                 !Decodes of this cycle that found the table full
  character(len=decode_row_length) result(max_decode_rows)
  character(len=live_cq_row_length) result2(max_decode_rows)

  common/decodes/ndecodes,ncand2,nQDecoderDone,nWDecoderBusy,              &
       nWTransmitting,kHzRequested,ndropped,result
  common/decodes2/result2

contains

! Adds a decode to the table shown by the GUI and published to the main
! program, and logs it in all_qmap.txt (unit 12).  text is the submode, the
! mode marker and the message ("60C% CQ ...").  A decode that finds the
! table full is counted in ndropped and not stored: writing it over the
! last row would lose a station that is already listed.
  subroutine add_decode_row(nhhmmss,frx,fsked,xdt,nsnr,text,datetime1)
    integer, intent(in) :: nhhmmss,nsnr
    real, intent(in) :: frx,fsked,xdt
    character(len=*), intent(in) :: text,datetime1
    character(len=decode_row_length) row

    write(row,1120) nhhmmss,frx,fsked,xdt,nsnr,trim(text)
1120 format(i6.6,f9.3,f7.1,f7.2,i5,2x,a)
    write(12,1130) datetime1,trim(row(7:))
1130 format(a13,1x,a)
    if(ndecodes.ge.max_decode_rows) then
       ndropped=ndropped+1
       return
    endif
    ndecodes=ndecodes+1
    result(ndecodes)=trim(row)//char(0)
    write(result2(ndecodes),1125) fsked    !liveCQ, fsked to 1 Hz
1125 format(f7.3)
    result2(ndecodes)=trim(result2(ndecodes))//char(0)
  end subroutine add_decode_row

end module qmap_decode_ipc
