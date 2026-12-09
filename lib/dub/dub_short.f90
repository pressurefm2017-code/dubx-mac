module dub_short
! "Short QSO" of DUB (dub28): the reply to a CQ carries locator and report together,
!     CALL1 CALL2 GRID4 +NN
! so that a QSO takes four transmissions - CQ; reply with grid and report; R+report; RR73 - instead
! of five or six (the idea of LQ8, HB9IPH).  77-bit message type i3=7, unused by WSJT-X (unpack77
! rejects i3 >= 6), sent in DUB frames only:
!     h22  hash of CALL1, the station called: it recognises its own call; others see <...>
!     c28  CALL2, a standard callsign (pack28)
!     g15  4-character locator, 0..32399, as in message type 1
!     r6   report + 30, -30..+33 dB
!     c3   check: the sum of the 71 bits before it, each weighted 1, 2 or 3, modulo 8 (the dub28
!          audit: without it about one random codeword in 66 unpacked as such a message)
!     i3=7.  With a decoder's knowledge (pack77_state) its hash tables are used, else the legacy ones.
  use packjt77, only: pack28,unpack28,ihashcall,hash22,save_hash_call,mycall13,pack77_state,   &
       hash22_for_state,save_hash_call_for_state
  implicit none
  private
  public :: dub_short_pack, dub_short_unpack, short_mycall
  public :: dub_frac_split, dub_frac_patch, dub_frac_whole, FRAC_G0, FRAC_N
  character(len=13), save :: short_mycall=' '   !Set by the decoder (dub_decode): own call for the hash
  integer, parameter :: NTOKENS=2063592, MAX22=4194304
! Reports in tenths of a dB (dub29): "CALL1 CALL2 [R]-25.4" is a message of type 1 (or 2) whose
! 15-bit grid/report field holds one of the 262 values that WSJT-X leaves unused, 32506..32767:
! -40.0 .. -13.9 dB in steps of 0.1 dB.  The calls stay where type 1 has them, so a-priori decoding
! (MyCall DxCall ???) works as before; outside that range the report is sent in whole dB.
  integer, parameter :: FRAC_G0=32506, FRAC_N=262
  real, parameter :: FRAC_LO=-40.0

contains

  logical function dub_short_pack(msg,c77,msgsent)
    character(len=*), intent(in) :: msg
    character(len=77), intent(out) :: c77
    character(len=37), intent(out) :: msgsent
    character(len=13) :: w(5),c1,c2
    integer nw,n22,n28,ig,ir,ios
    dub_short_pack=.false.
    c77=' '
    msgsent=' '
    call words(msg,w,nw)
    if(nw.ne.4) return
    if(.not.isgrid(w(3)) .or. len_trim(w(4)).lt.2) return
    if(w(4)(1:1).ne.'+' .and. w(4)(1:1).ne.'-') return
    read(w(4),*,iostat=ios) ir
    if(ios.ne.0 .or. ir.lt.-30 .or. ir.gt.33) return
    c1=w(1)
    c2=w(2)
    if(index(c1,'<').gt.0 .or. index(c2,'<').gt.0) return
    call pack28(c2,n28)
    if(n28.lt.NTOKENS+MAX22) return              !CALL2 must be a standard callsign
    n22=ihashcall(c1,22)
    ig=(ichar(w(3)(1:1))-65)*1800 + (ichar(w(3)(2:2))-65)*100 + (ichar(w(3)(3:3))-48)*10  &
         + ichar(w(3)(4:4))-48
    write(c77,'(b22.22,b28.28,b15.15,b6.6,b3.3,b3.3)') n22,n28,ig,ir+30,0,7
    write(c77(72:74),'(b3.3)') check3(c77)
    write(msgsent,'(a,1x,a,1x,a4,1x,a)') trim(c1),trim(c2),w(3)(1:4),trim(fmt_rpt(ir))
    dub_short_pack=.true.
  end function dub_short_pack

  subroutine dub_short_unpack(c77,mycall,decoded,ok,knowledge)
! mycall may be blank: the hash table of calls heard is asked then (and always, for others).
    character(len=77), intent(in) :: c77
    character(len=*), intent(in) :: mycall
    character(len=37), intent(out) :: decoded
    logical, intent(out) :: ok
    type(pack77_state), pointer, intent(in), optional :: knowledge
    logical lstate
    character(len=13) :: c1,c2,me
    character(len=4) :: g
    integer n22,n28,ig,ir,isp,i3,ios,n10,n12,n22b
    logical okc
    decoded=' '
    ok=.false.
    lstate=.false.
    if(present(knowledge)) lstate=associated(knowledge)
    read(c77,'(b22,b28,b15,b6,b3,b3)',iostat=ios) n22,n28,ig,ir,isp,i3
    if(ios.ne.0 .or. i3.ne.7 .or. isp.ne.check3(c77) .or. ig.ge.32400 .or. ir.gt.63) return
    call unpack28(n28,c2,okc)
    if(.not.okc .or. n28.lt.NTOKENS+MAX22) return
    me=mycall
    if(len_trim(me).eq.0) me=short_mycall
    if(len_trim(me).eq.0) me=mycall13
    c1='<...>'
    if(len_trim(me).gt.0) then
       if(ihashcall(me,22).eq.n22) c1=me
    endif
    if(c1.eq.'<...>') then
       if(lstate) then
          call hash22_for_state(knowledge,n22,c1)
       else
          call hash22(n22,c1)
       endif
    endif
    g(1:1)=char(65+ig/1800)
    g(2:2)=char(65+mod(ig/100,18))
    g(3:3)=char(48+mod(ig/10,10))
    g(4:4)=char(48+mod(ig,10))
    write(decoded,'(a,1x,a,1x,a4,1x,a)') trim(c1),trim(c2),g,trim(fmt_rpt(ir-30))
    if(lstate) then                               !So that later hashed references to it resolve
       call save_hash_call_for_state(knowledge,c2,n10,n12,n22b)
    else
       call save_hash_call(c2,n10,n12,n22b)
    endif
    ok=.true.
  end subroutine dub_short_unpack

  ! msg with a report in tenths -> the message with the report rounded to a whole dB (to be packed as
  ! type 1) and the g15 value that carries the tenths, -1 outside -40.0..-13.9 dB (sent in whole dB);
  ! .false. if the report is not in tenths
  logical function dub_frac_split(msg,msgint,ig15)
    character(len=*), intent(in) :: msg
    character(len=37), intent(out) :: msgint
    integer, intent(out) :: ig15
    character(len=13) :: w(5),r
    integer nw,n,i0,k,ios
    real x
    dub_frac_split=.false.
    msgint=' '
    ig15=-1
    call words(msg,w,nw)
    if(nw.ne.3) return
    r=w(3)
    i0=1
    if(r(1:1).eq.'R') i0=2
    n=len_trim(r)
    if(r(i0:i0).ne.'+' .and. r(i0:i0).ne.'-') return
    if(n-i0.ne.4 .or. r(n-1:n-1).ne.'.') return             !sign, two digits, point, one digit
    if(verify(r(i0+1:i0+2)//r(n:n),'0123456789').ne.0) return
    read(r(i0:n),*,iostat=ios) x
    if(ios.ne.0 .or. x.lt.-50.0 .or. x.gt.49.9) return
    msgint=trim(w(1))//' '//trim(w(2))//' '//r(1:i0-1)//fmt_rpt(nint(x))
    k=nint((x-FRAC_LO)*10.0)
    if(k.ge.0 .and. k.lt.FRAC_N) ig15=FRAC_G0+k
    dub_frac_split=.true.
  end function dub_frac_split

  ! g15 value of the tenths -> the whole-dB report that type 1 carries in its place (index form)
  integer function dub_frac_whole(ig15)
    integer, intent(in) :: ig15
    integer isnr
    isnr=nint(FRAC_LO+0.1*(ig15-FRAC_G0))
    dub_frac_whole=isnr+35                      !as pack77_report_index_from_snr: -30..+50 -> 5..85,
    if(isnr.lt.-30) dub_frac_whole=isnr+136     !-50..-31 -> 86..105
    dub_frac_whole=32400+dub_frac_whole
  end function dub_frac_whole

  ! the last word of decoded (the whole-dB report, "-25" or "R-25") -> the report in tenths
  subroutine dub_frac_patch(decoded,ig15)
    character(len=37), intent(inout) :: decoded
    integer, intent(in) :: ig15
    character(len=5) rt
    integer n,i
    n=len_trim(decoded)
    i=index(decoded(1:n),' ',back=.true.)
    if(i.le.0) return
    write(rt,'(sp,f5.1)') FRAC_LO+0.1*(ig15-FRAC_G0)
    if(decoded(i+1:i+1).eq.'R') then
       decoded=decoded(1:i)//'R'//rt
    else
       decoded=decoded(1:i)//rt
    endif
  end subroutine dub_frac_patch

  integer function check3(c77)
    character(len=77), intent(in) :: c77
    integer k
    check3=0
    do k=1,71
       if(c77(k:k).eq.'1') check3=check3 + mod(k,3)+1
    enddo
    check3=mod(check3,8)
  end function check3

  character(len=3) function fmt_rpt(ir)
    integer, intent(in) :: ir
    if(ir.ge.0) then
       write(fmt_rpt,'(a1,i2.2)') '+',ir
    else
       write(fmt_rpt,'(a1,i2.2)') '-',-ir
    endif
  end function fmt_rpt

  logical function isgrid(g)
    character(len=*), intent(in) :: g
    isgrid=len_trim(g).eq.4
    if(.not.isgrid) return
    isgrid=g(1:1).ge.'A' .and. g(1:1).le.'R' .and. g(2:2).ge.'A' .and. g(2:2).le.'R' .and.     &
         g(3:3).ge.'0' .and. g(3:3).le.'9' .and. g(4:4).ge.'0' .and. g(4:4).le.'9' .and.        &
         g(1:4).ne.'RR73'
  end function isgrid

  subroutine words(msg,w,nw)
    character(len=*), intent(in) :: msg
    character(len=13), intent(out) :: w(5)
    integer, intent(out) :: nw
    integer i,i0,n
    w=' '
    nw=0
    n=len_trim(msg)
    i=1
    do while(i.le.n)
       if(msg(i:i).eq.' ') then
          i=i+1
          cycle
       endif
       i0=i
       do while(i.le.n)
          if(msg(i:i).eq.' ') exit
          i=i+1
       enddo
       nw=nw+1
       if(nw.gt.5 .or. i-i0.gt.13) then
          nw=99
          return
       endif
       w(nw)=msg(i0:i-1)
    enddo
  end subroutine words

end module dub_short

! A self-check of the packing (dub_short_selftest in dubdec -T): pack and unpack three messages.
subroutine dub_short_selftest(nfail)
  use dub_short
  implicit none
  integer, intent(out) :: nfail
  character(len=77) :: c77
  character(len=37) :: sent,dec
  logical ok
  character(len=37) :: m(4)
  integer i
  m(1)='K1ABC W9XYZ EN37 -15'
  m(2)='EA8DUB SM5XYZ JO89 +03'
  m(3)='K1ABC W9XYZ EN37 -31'           !(report out of range: not this message)
  m(4)='K1ABC W9XYZ EN37'               !(three words: not this message)
  nfail=0
  do i=1,4
     ok=dub_short_pack(m(i),c77,sent)
     if(i.ge.3) then
        if(ok) nfail=nfail+1
        cycle
     endif
     if(.not.ok) then
        nfail=nfail+1
        cycle
     endif
     call dub_short_unpack(c77,m(i)(1:index(m(i),' ')-1),dec,ok)
     if(.not.ok .or. dec.ne.m(i)) then
        nfail=nfail+1
        write(*,*) 'dub_short: ',trim(m(i)),' -> ',trim(dec)
     endif
  enddo
end subroutine dub_short_selftest

! dub29: reports in tenths through packjt77 (dub_short_selftest's caller adds the failures)
subroutine dub_frac_selftest(nfail)
  use dub_short
  use packjt77, only: pack77_legacy_truncating_fallback, unpack77
  implicit none
  integer, intent(out) :: nfail
  character(len=37) :: m(6),mi,dec
  character(len=77) :: c77
  integer i,ig15,i3,n3,g
  logical ok
  m(1)='K1ABC W9XYZ -25.4'
  m(2)='K1ABC W9XYZ R-31.0'
  m(3)='EA8DUB SM5XYZ -14.0'
  m(4)='K1ABC W9XYZ -40.0'
  m(5)='K1ABC W9XYZ -12.5'                !(out of range: whole dB, -13)
  m(6)='K1ABC W9XYZ -25'                  !(whole dB: not this message)
  nfail=0
  do i=1,6
     ok=dub_frac_split(m(i),mi,ig15)
     if(i.eq.5) then
        if(.not.ok .or. ig15.ge.0 .or. mi.ne.'K1ABC W9XYZ -13') nfail=nfail+1
        cycle
     endif
     if(i.eq.6) then
        if(ok) nfail=nfail+1
        cycle
     endif
     if(.not.ok) then
        nfail=nfail+1
        cycle
     endif
     call pack77_legacy_truncating_fallback(mi,i3,n3,c77)
     read(c77(60:74),'(b15)') g
     if(i3.ne.1 .or. g.ne.dub_frac_whole(ig15)) then
        nfail=nfail+1
        write(*,*) 'dub_frac: ',trim(m(i)),' packs as i3',i3,' g15',g,dub_frac_whole(ig15)
        cycle
     endif
     write(c77(60:74),'(b15.15)') ig15
     write(c77(60:74),'(b15.15)') dub_frac_whole(ig15)      !(the receiver's step: whole dB, unpack, patch)
     call unpack77(c77,0,dec,ok)
     call dub_frac_patch(dec,ig15)
     if(.not.ok .or. dec.ne.m(i)) then
        nfail=nfail+1
        write(*,*) 'dub_frac: ',trim(m(i)),' -> ',trim(dec)
     endif
  enddo
end subroutine dub_frac_selftest
