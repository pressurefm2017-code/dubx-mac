module dub_tx
  use packjt77, only: pack77_state,pack77_legacy_truncating_fallback,       &
       pack77_legacy_truncating_fallback_for_state,unpack77,unpack77_for_state
  private
  public :: gendub_for_state

contains

! gendub, packing with knowledge's hash tables, or without it packjt77's own,
! and encoding with codec (dub_enc), or without it the thread's selected one.
subroutine gendub_for_state(msg0,ichk,msgsent,itone,i3,n3,iflag,knowledge,codec,c77out)

! Encodes a DUB message to yield itone(1:71)

  use iso_c_binding, only: c_ptr
  use dub_codec, only: dub_enc
  use dub_frame, only: DUB_NSYM,dub_frame_tones
  use dub_short, only: dub_short_pack, dub_frac_split, dub_frac_patch, dub_frac_whole
  type(pack77_state), pointer, intent(in) :: knowledge
  type(c_ptr), intent(in), optional :: codec
  character(len=77), intent(out), optional :: c77out   !Packed message (for gendub2)
  character*37 msg0               !Message to be generated
  character*37 msgsent            !Message as it will be received
  character*37 msgp               !Message as packed (a report in tenths: rounded, dub29)
  character*77 c77
  logical frac
  integer ig15f
  logical unpk77_success
  integer itone(DUB_NSYM)
  integer dgen(13)
  integer sent(63)

  if(msg0(1:1).eq.'@') then
     read(msg0(2:5),*,end=1,err=1) nfreq
     go to 2
1    nfreq=1000
2    itone(1)=nfreq
     write(msgsent,1000) nfreq
1000 format(i5,' Hz')
     goto 999
  endif
  i3=-1
  n3=-1
  c77=' '
  unpk77_success=.false.
  if(dub_short_pack(msg0,c77,msgsent)) then   !"CALL1 CALL2 GRID +NN": the short-QSO reply (dub28)
     i3=7
     n3=0
     go to 10
  endif
  frac=dub_frac_split(msg0,msgp,ig15f)    !"CALL1 CALL2 -25.4": type 1 with the tenths in g15 (dub29)
  if(.not.frac) msgp=msg0
  if(associated(knowledge)) then
     call pack77_legacy_truncating_fallback_for_state(knowledge,msgp,i3,n3,c77)
  else
     call pack77_legacy_truncating_fallback(msgp,i3,n3,c77)
  endif
  if(i3.lt.0 .or. n3.lt.0) go to 998
  read(c77(60:74),'(b15)',err=998) ng15
  if(ng15.eq.32373) c77(60:74)='111111010010011'    !Message is RR73
  if(associated(knowledge)) then
     call unpack77_for_state(knowledge,c77,0,msgsent,unpk77_success)
  else
     call unpack77(c77,0,msgsent,unpk77_success)
  endif    !Unpack to get msgsent
  if(frac .and. ig15f.ge.0 .and. unpk77_success .and. (i3.eq.1 .or. i3.eq.2)) then
     read(c77(60:74),'(b15)') ng15
     if(ng15.eq.dub_frac_whole(ig15f)) then   !(the whole-dB report is where the tenths go)
        write(c77(60:74),'(b15.15)') ig15f
        call dub_frac_patch(msgsent,ig15f)
     endif
  endif
10 continue
  if(present(c77out)) c77out=c77
  read(c77,1001,err=998) dgen
1001 format(12b6.6,b5.5)
  dgen(13)=2*dgen(13)+iflag     !Convert 77-bit to 78-bit payload; iflag is the spare 78th bit
  if(ichk.eq.1) go to 999       !Return if checking only
  call dub_enc(dgen,sent,codec) !Encode message, dgen(1:13) ==> sent(1:63)

  call dub_frame_tones(sent,itone)

  go to 999
998 dgen=0
  sent=0
  itone=0
  i3=-1
  n3=-1
  msgsent='*** bad message ***                  '
999 return
end subroutine gendub_for_state

end module dub_tx

! With the selected decoder's knowledge, if any (lib/qra/dub/dub.f90 dub_work).
subroutine gendub(msg0,ichk,msgsent,itone,i3,n3,iflag)
  use packjt77, only: pack77_state
  use dub, only: dub_work
  use dub_tx, only: gendub_for_state
  character*37 msg0,msgsent
  integer itone(71)
  type(pack77_state), pointer :: knowledge

  knowledge=>null()
  if(associated(dub_work)) knowledge=>dub_work%knowledge
  call gendub_for_state(msg0,ichk,msgsent,itone,i3,n3,iflag,knowledge)
end subroutine gendub

! DUB2 (1024-tone frames, lib/dub/dub2.f90): encodes a message to yield
! itone(1:23) (nvar=1) or itone(1:46) (nvar=2).
subroutine gendub2(msg0,ichk,msgsent,itone,i3,n3,iflag,nvar)
  use packjt77, only: pack77_state
  use dub, only: dub_work
  use dub_tx, only: gendub_for_state
  use dub2, only: dub2_nsym,dub2_gen
  character*37 msg0,msgsent
  character*77 c77
  integer itone(*),itone1(71)
  type(pack77_state), pointer :: knowledge

  knowledge=>null()
  if(associated(dub_work)) knowledge=>dub_work%knowledge
  itone1=0
  c77=' '
  call gendub_for_state(msg0,1,msgsent,itone1,i3,n3,iflag,knowledge,c77out=c77)   !Pack and check only
  itone(1:dub2_nsym(nvar))=0
  if(msg0(1:1).eq.'@') then
     itone(1)=itone1(1)            !Tune tone frequency
  else if(i3.ge.0 .and. n3.ge.0 .and. ichk.ne.1) then
     call dub2_gen(c77,iflag,nvar,itone)
  endif
end subroutine gendub2

! Frame parameters of DUB-<ntrperiod><A-E> for the GUI (DubProfile.hpp): samples per
! symbol at 12000 Hz, symbols per frame, number of tones, tone spacing in Hz.
subroutine dub_profile(ntrperiod,nsubmode,nsps,nsym,ntones,spacing)
  use dub_frame, only: dub_nsps,DUB_NSYM,dub_mult
  use dub2, only: dub_is_v2,dub2_nsps,dub2_nsym,dub2_variant,dub2_ntones,dub2_spacing
  integer, intent(in) :: ntrperiod,nsubmode
  integer, intent(out) :: nsps,nsym,ntones
  real*8, intent(out) :: spacing
  integer mult
  mult=dub_mult(ntrperiod,nsubmode)
  if(dub_is_v2(ntrperiod,mult)) then
     nsps=dub2_nsps(ntrperiod,dub2_variant(mult))
     nsym=dub2_nsym(dub2_variant(mult))
     ntones=dub2_ntones(dub2_variant(mult))
     spacing=dub2_spacing(ntrperiod,mult)
  else
     nsps=dub_nsps(ntrperiod)
     nsym=DUB_NSYM
     ntones=65
     spacing=mult*12000.d0/nsps
  endif
end subroutine dub_profile

! gendub or gendub2, whichever frame DUB-<ntrperiod><A-E> uses.
subroutine gendubx(msg0,ichk,msgsent,itone,i3,n3,iflag,ntrperiod,nsubmode)
  use dub2, only: dub_is_v2,dub2_variant
  use dub_frame, only: dub_mult
  character*37 msg0,msgsent
  integer itone(*)
  if(dub_is_v2(ntrperiod,dub_mult(ntrperiod,nsubmode))) then
     call gendub2(msg0,ichk,msgsent,itone,i3,n3,iflag,dub2_variant(dub_mult(ntrperiod,nsubmode)))
  else
     call gendub(msg0,ichk,msgsent,itone,i3,n3,iflag)
  endif
end subroutine gendubx
