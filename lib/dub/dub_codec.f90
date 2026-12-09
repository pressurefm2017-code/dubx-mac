module dub_codec
  use iso_c_binding
  implicit none
  private
  public :: dub_codec_create, dub_codec_destroy, select_dub_codec, dub_codec_status
  public :: dub_enc, dub_intrinsics_ff, dub_dec, dub_dec_fullaplist, dub_cw_msg
  public :: dub_enc_last, try_old, last_old

  ! Codec selection is scoped to one serialized decoder operation on its thread.
  type(c_ptr), save :: selected_codec=c_null_ptr
  integer, save :: codec_status=0
  !$omp threadprivate(selected_codec,codec_status)

  interface
    function dub_codec_create() bind(C) result(handle)
      import c_ptr
      type(c_ptr) :: handle
    end function
    subroutine dub_codec_destroy(handle) bind(C)
      import c_ptr
      type(c_ptr), value :: handle
    end subroutine
    integer(c_int) function codec_encode(handle,x,y) bind(C,name="dub_codec_encode")
      import c_ptr,c_int
      type(c_ptr), value :: handle
      integer(c_int), intent(in) :: x(*)
      integer(c_int), intent(out) :: y(*)
    end function
    integer(c_int) function codec_intrinsics(handle,s3,submode,b90ts,fading,prob) &
        bind(C,name="dub_codec_intrinsics")
      import c_ptr,c_int,c_float
      type(c_ptr), value :: handle
      real(c_float), intent(in) :: s3(*)
      integer(c_int), value :: submode,fading
      real(c_float), value :: b90ts
      real(c_float), intent(out) :: prob(*)
    end function
    integer(c_int) function codec_decode(handle,s3,prob,mask,symbols,maxiters,esnodb,xdec,rc) &
        bind(C,name="dub_codec_decode")
      import c_ptr,c_int,c_float
      type(c_ptr), value :: handle
      real(c_float), intent(in) :: s3(*),prob(*)
      integer(c_int), intent(in) :: mask(*),symbols(*)
      integer(c_int), value :: maxiters
      real(c_float), intent(out) :: esnodb
      integer(c_int), intent(out) :: xdec(*),rc
    end function
    integer(c_int) function codec_fullaplist(handle,s3,prob,words,ncw,esnodb,xdec,plog,rc) &
        bind(C,name="dub_codec_decode_fullaplist")
      import c_ptr,c_int,c_float
      type(c_ptr), value :: handle
      real(c_float), intent(in) :: s3(*),prob(*)
      integer(c_int), intent(in) :: words(*)
      integer(c_int), value :: ncw
      real(c_float), intent(out) :: esnodb,plog
      integer(c_int), intent(out) :: xdec(*),rc
    end function
    subroutine legacy_encode(x,y) bind(C,name="dub_enc_")
      import c_int
      integer(c_int), intent(in) :: x(*)
      integer(c_int), intent(out) :: y(*)
    end subroutine
    subroutine legacy_intrinsics(s3,submode,b90ts,fading,prob) bind(C,name="dub_intrinsics_ff_")
      import c_int,c_float
      real(c_float), intent(in) :: s3(*),b90ts
      integer(c_int), intent(in) :: submode,fading
      real(c_float), intent(out) :: prob(*)
    end subroutine
    subroutine legacy_decode(s3,prob,mask,symbols,maxiters,esnodb,xdec,rc) bind(C,name="dub_dec_")
      import c_int,c_float
      real(c_float), intent(in) :: s3(*),prob(*)
      integer(c_int), intent(in) :: mask(*),symbols(*),maxiters
      real(c_float), intent(out) :: esnodb
      integer(c_int), intent(out) :: xdec(*),rc
    end subroutine
    subroutine legacy_fullaplist(s3,prob,words,ncw,esnodb,xdec,plog,rc) bind(C,name="dub_dec_fullaplist_")
      import c_int,c_float
      real(c_float), intent(in) :: s3(*),prob(*)
      integer(c_int), intent(in) :: words(*),ncw
      real(c_float), intent(out) :: esnodb,plog
      integer(c_int), intent(out) :: xdec(*),rc
    end subroutine
  end interface

  interface
    subroutine dub3_enc(x,y) bind(C,name="dub3_enc")
      import c_int
      integer(c_int), intent(in) :: x(13)
      integer(c_int), intent(out) :: y(63)
    end subroutine
    subroutine dub3_msg(y,x) bind(C,name="dub3_msg")
      import c_int
      integer(c_int), intent(in) :: y(63)
      integer(c_int), intent(out) :: x(13)
    end subroutine
    subroutine dub3_dec(prob,mask,sym,maxiter,x,ok) bind(C,name="dub3_dec")
      import c_int,c_float
      real(c_float), intent(in) :: prob(64,63)
      integer(c_int), intent(in) :: mask(13),sym(13),maxiter
      integer(c_int), intent(out) :: x(13),ok
    end subroutine
  end interface
! The code of the 64-tone frames.  1: DUB's own (lib/dub/dub3_code.c).  0: the QRA(15,65) code
! these frames had up to dub25 (the code of Q65) - kept for comparisons, environment variable
! DUB_CODE=QRA.
  integer, save :: icode=-1
! Frames of dub25 and older (the QRA code) are still read by the wide receiver (dub_mw.f90): when
! the own code does not decode, the QRA decoder - with its 12-bit CRC - is tried, and a decode so
! found is reported as one of an old version (dub28).  try_old: set by the caller around its
! calls; last_old: the last dub_dec decoded with the QRA code.  DUB_NOOLD switches it off.
  logical, save :: try_old=.false., last_old=.false.
  !$omp threadprivate(try_old,last_old)

contains

  real function tau3()
    character(len=16) :: env
    integer :: i
    real, save :: t=-1.0
    if(t.lt.0.0) then
      t=60.0
      call get_environment_variable('DUB3_TAU',env,status=i)   !(tests)
      if(i.eq.0) read(env,*) t
    endif
    tau3=t
  end function

  logical function own_code()
    character(len=8) :: env
    integer :: i
    if(icode.lt.0) then
      call get_environment_variable('DUB_CODE',env,status=i)
      icode=1
      if(i.eq.0 .and. (env(1:1).eq.'Q' .or. env(1:1).eq.'q')) icode=0
    endif
    own_code=icode.eq.1
  end function

  subroutine select_dub_codec(handle)
    type(c_ptr), intent(in) :: handle
    selected_codec=handle
    codec_status=0
  end subroutine

  integer function dub_codec_status()
    dub_codec_status=codec_status
  end function

  ! With codec, that codec (null: the legacy one), whatever this thread selected.
  subroutine dub_enc(x,y,codec)
    integer, intent(in) :: x(13)
    integer, intent(out) :: y(63)
    type(c_ptr), intent(in), optional :: codec
    y=0
    if(own_code()) then
      call dub3_enc(x,y)
      return
    endif
    if(present(codec)) then
      if(.not.c_associated(codec)) then
        call legacy_encode(x,y)
      else if(codec_encode(codec,x,y)/=0) then
        y=0
      endif
      return
    endif
    if(codec_status/=0) return
    if(c_associated(selected_codec)) then
      codec_status=codec_encode(selected_codec,x,y)
    else
      call legacy_encode(x,y)
    endif
  end subroutine

  logical function old_debug()
    character(len=8) :: env
    integer :: i
    integer, save :: n=-1
    if(n.lt.0) then
      call get_environment_variable('DUB_OLDDEBUG',env,status=i)
      n=merge(1,0,i.eq.0)
    endif
    old_debug=n.eq.1
  end function

  logical function old_enabled()
    character(len=8) :: env
    integer :: i
    integer, save :: n=-1
    if(n.lt.0) then
      call get_environment_variable('DUB_NOOLD',env,status=i)
      n=merge(0,1,i.eq.0)
    endif
    old_enabled=n.eq.1
  end function

! The 63 tones of x in the code that last decoded (the QRA code for a frame of dub25 or older).
  subroutine dub_enc_last(x,y)
    integer, intent(in) :: x(13)
    integer, intent(out) :: y(63)
    integer :: k
    if(last_old) then
      if(c_associated(selected_codec)) then
        k=codec_encode(selected_codec,x,y)
      else
        call legacy_encode(x,y)
      endif
    else
      call dub_enc(x,y)
    endif
  end subroutine

  subroutine dub_cw_msg(cw,x)
! The 13 message symbols of a codeword given by its 63 tones.
    integer, intent(in) :: cw(63)
    integer, intent(out) :: x(13)
    if(own_code()) then
      call dub3_msg(cw,x)
    else
      x=cw(1:13)                          !(the QRA code is systematic and sent as it is)
    endif
  end subroutine

  subroutine dub_intrinsics_ff(s3,submode,b90ts,fading,prob)
    real, intent(in) :: s3(*)
    integer, intent(in) :: submode,fading
    real, intent(in) :: b90ts
    real, intent(out) :: prob(64,63)
    prob=0
    if(codec_status/=0) return
    if(c_associated(selected_codec)) then
      codec_status=codec_intrinsics(selected_codec,s3,submode,b90ts,fading,prob)
    else
      call legacy_intrinsics(s3,submode,b90ts,fading,prob)
    endif
  end subroutine

  subroutine dub_dec(s3,prob,mask,symbols,maxiters,esnodb,xdec,rc)
    real, intent(in) :: s3(*),prob(64,63)
    integer, intent(in) :: mask(13),symbols(13),maxiters
    real, intent(out) :: esnodb
    integer, intent(out) :: xdec(13),rc
    integer :: iok,k,y3(63)
    real :: dens
    esnodb=0
    xdec=0
    rc=-1
    last_old=.false.
    if(own_code()) then
      call dub3_dec(prob,mask,symbols,max(maxiters,50),xdec,iok)
! The code carries no check sum: a codeword is a decode only when the tones received speak
! for it - TAU3 bits of information over the 63 symbols (a codeword the decoder settles on
! in noise holds about 30).  Every path that decodes goes through here.
      if(iok.ne.0) then
        call dub3_enc(xdec,y3)
        dens=0.
        do k=1,63
          dens=dens+log(64.0*max(prob(y3(k)+1,k),1.e-30))
        enddo
        dens=dens/0.6931472
        if(dens.ge.tau3()) then
          rc=0
        else
          xdec=0
        endif
      endif
      if(rc.lt.0 .and. try_old .and. old_enabled()) then
        if(c_associated(selected_codec)) then
          k=codec_decode(selected_codec,s3,prob,mask,symbols,maxiters,esnodb,xdec,rc)
        else
          call legacy_decode(s3,prob,mask,symbols,maxiters,esnodb,xdec,rc)
        endif
        if(old_debug()) write(0,*) 'dub_codec: QRA try rc',rc,' assoc',c_associated(selected_codec),' status',codec_status
        if(rc.ge.0) then
          last_old=.true.
        else
          xdec=0
        endif
      endif
      return
    endif
    if(codec_status/=0) return
    if(c_associated(selected_codec)) then
      codec_status=codec_decode(selected_codec,s3,prob,mask,symbols,maxiters,esnodb,xdec,rc)
    else
      call legacy_decode(s3,prob,mask,symbols,maxiters,esnodb,xdec,rc)
    endif
  end subroutine

  subroutine dub_dec_fullaplist(s3,prob,words,ncw,esnodb,xdec,plog,rc)
    real, intent(in) :: s3(*),prob(64,63)
    integer, intent(in) :: words(*),ncw
    real, intent(out) :: esnodb,plog
    integer, intent(out) :: xdec(13),rc
    esnodb=0
    plog=0
    xdec=0
    rc=-1
    if(codec_status/=0) return
    if(c_associated(selected_codec)) then
      codec_status=codec_fullaplist(selected_codec,s3,prob,words,ncw,esnodb,xdec,plog,rc)
    else
      call legacy_fullaplist(s3,prob,words,ncw,esnodb,xdec,plog,rc)
    endif
! (the list search itself only scores the codewords it is given; the message of the
! chosen one is read from its tones)
    if(own_code() .and. rc.ge.0 .and. rc.lt.ncw) call dub3_msg(words(63*rc+1:63*rc+63),xdec)
  end subroutine

end module dub_codec
