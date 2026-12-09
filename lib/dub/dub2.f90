module dub2
! DUB2 frame and receiver.
!
! Signal: 1024-FSK.  Two frame variants, chosen by the tone-spacing multiplier:
!   nvar=1 (mode_dub=1, steady channel):  23 symbols = 20 data + 3 pilots
!   nvar=2 (mode_dub>1, Doppler spread):  46 symbols of half the length = 40 data + 6 pilots
! Tone spacing is mode_dub times the reciprocal of the nvar=1 symbol length.
! Message: 77 bits + spare flag bit + 2 check bits = 8 symbols of GF(1024),
! Reed-Solomon coded into the data tones (lib/dub/dub2_codec.c).
!
! Receiver: spectrogram with 1/8-symbol time steps and 1/4-bin frequency steps,
! noise-normalised per bin; a likelihood map "a frame starts here" over the whole
! search range (pilots in their cells, data symbols averaged over the 1024
! tones); the strongest peaks go to the soft decoder.  No frequency hint needed.
! Reference model with the same algorithm: lib/dub/ref/dub2_wave.py.

  use, intrinsic :: iso_c_binding
  use dub2_nn, only: dub2_nn_ll
  use dub2_nn3, only: dub2_nn3_ll, DUB2_NN3_NC
  use dub2_nnb, only: dub2_nnb_ll
  use dub_time, only: dub_left,dub_time_extend,dub_elapsed
  use dub2_nn16, only: dub2_nn16_ll
  implicit none
  private
  public :: DUB2_Q, DUB2_NSYMMAX, dub2_variant, dub2_nsym, dub2_nsps, dub_is_v2, dub2_gen, dub2_rx
  public :: dub2_ntones, dub2_spacing, dub2_bw, dub2_kmult
  public :: dub2_clear_avg, dub2_set_offsets
  public :: dub2_more, dub2_late, DUB2_TLATE
  public :: dub2_navail, dub2_hard

! nvar=3 (mode_dub=1 since dub11): 256-FSK, 28 symbols = 25 data + 3 pilots, 10 symbols of
! GF(256).  A quarter of the bandwidth of nvar=1 for about 0.3 dB (the symbols are nearly as
! long), and a quarter of the cells to search.  nvar=1 is no longer selected by any letter.
! nvar=4 (mode_dub=2, submode B): 256-FSK, 56 symbols of half the length = 50 data + 6 pilots,
! tones two symbol rates of nvar=3 apart: for Doppler spread, as nvar=2 was, in a third of its width.
! nvar=5 (mode_dub=1 since dub13, submode A): 64-FSK, 32 symbols = 29 data + 3 pilots, 13 symbols
! of GF(64) = the 78 payload bits, no check bits (the density threshold does their work).
! 80 Hz at 30 s - under 40% of Q65-30A - for 0.4 dB of the bound of nvar=3 (sim/cap.py).
  integer, parameter :: DUB2_Q=1024, DUB2_K=13, DUB2_NMAX=50, DUB2_NSYMMAX=56, DUB2_NPMAX=6
! Pilot symbols (1-based) and their tones, per variant.
! The first symbol is a pilot on a tone below 100: the GUI's modulator takes a
! first tone number >= 100 as "send a plain carrier at that frequency".
  integer, parameter :: ipilot(DUB2_NPMAX,7)=reshape([1,11,21,0,0,0, 1,11,20,28,37,44, 1,14,27,0,0,0,  &
       1,12,23,34,45,56, 1,16,31,0,0,0, 1,14,27,40,0,0, 1,11,22,32,0,0],[DUB2_NPMAX,7])
  integer, parameter :: ptone(DUB2_NPMAX,7)=reshape([57,853,512,0,0,0, 57,853,512,60,700,300, 57,201,128,0,0,0,  &
       57,201,128,60,180,30, 11,50,29,0,0,0, 3,12,7,10,0,0, 3,12,7,10,0,0],[DUB2_NPMAX,7])
! Data symbol k is sent on tone  ieor(gfmul(code symbol, smul(k)), scramble(k)),
! the product taken in GF(1024).  Without the exclusive-or a steady carrier is a
! valid codeword (all code symbols equal), and so is a frame heard one symbol late
! (the code is cyclic).  Without the multiplication a frame heard one tone off is,
! in every symbol whose tone is even, the codeword "all symbols changed by one".
  integer, parameter :: scramble(DUB2_NMAX)=[ &
        309,  26, 488, 720, 785, 736, 677, 849, 620, 166, &
        361, 182, 715, 719, 799, 820, 464, 644, 197, 941, &
        972, 759,1017,  98, 900,  48, 246, 529, 699, 192, &
        154,  81, 557, 940, 507, 163, 892, 526, 845, 798, &
        611, 349,  72, 988, 425, 266, 731, 119, 904, 453]
  integer, parameter :: smul(DUB2_NMAX)=[ &
        217, 970, 221, 652, 416, 879, 954, 347, 518, 664, &
        331, 590,  15, 520, 195, 706,   8, 780, 535, 516, &
        645,1017, 374, 963, 252, 579, 449, 576, 367, 573, &
        265, 854, 897, 725,  39, 231, 588, 447, 414, 470, &
        333, 619, 142, 877, 501,  93, 762, 285, 950, 407]
  integer, save :: tmap(0:DUB2_Q-1,DUB2_NMAX,4) !Tone of a code symbol, per data symbol ...
  integer, save :: imap(0:DUB2_Q-1,DUB2_NMAX,4) !... and the code symbol of a tone; (:,:,2) GF(256), (:,:,3) GF(64)
  logical, save :: maps_ready=.false.
  integer, parameter :: PAD=4, NSTEP=8      !Spectrogram oversampling in frequency and time
! (the tone spacing of A and B in symbol rates: dub2_kmult)
  integer, parameter :: DSTEP=2             !Drift search step: quarter-bins over the whole frame
  integer, parameter :: NDRWIDE=24          !... and searched in the normal time range only (see dub2_rx)
  integer, parameter :: NDRAUTO=8           !Drift steps searched even with Max Drift = 0
  real, parameter :: DRPEN=2.5              !Log-likelihood a drifting alignment must gain over the steady one
  integer, parameter :: MAXT=8              !A-priori candidates per message symbol (DUB2_MAXT in C)
  real, parameter :: LN2=0.6931472
! Accept a codeword above 80 message bits + 13 (false-decode margin) + 5 (several
! candidates and channel models per period) - 2 (check bits) of information density.
  real, parameter :: TAU=96.0
  integer, parameter :: NAPBITS=29          !Bits fixed by an a-priori first callsign (28 + its flag)
  real, parameter :: TLIMIT=0.95            !Seconds a decode may take (the operator's requirement: one second)
  real, parameter :: LLCAP=25.0             !Ceiling of a cell's log-likelihood ratio (see to_dens)
  real, parameter :: CROWDB=100.0             !Submode B: the share of strong cells that makes a crowded band (see the carriers)
  real, parameter :: CARTHR=6.0             !Carrier blanking: a cell this far above the noise (=1) is "strong"
  integer, parameter :: NCW=16*PAD          !... and the fastest carrier drift followed, quarter-bins per symbol

  real, allocatable, save :: xfft(:,:)      !FFT buffers, one column per thread.  four2a keys its plans on
                                            !the array address, so they are kept between calls and only grow.
                                            !ponytail: one dub2_rx at a time; two concurrent calls would share these

! Averaging: likelihoods of the best alignments near the QSO frequency, kept for the
! last NAVG periods of each T/R sequence (even, odd) and summed across periods.
  integer, parameter :: NAVG=3, NAC=3
  type avg_store
     integer :: n=0                         !Periods stored; slot 1 is the newest
     integer :: key(5)=-1
     integer :: nc(2,NAVG)=0
     real, allocatable :: ll(:,:,:,:,:)     !(code symbol, data symbol, sync model, candidate, slot)
  end type avg_store
  type(avg_store), save :: avg(0:1)

! Deep accumulation: the normalised spectra of a window around the QSO frequency, kept for
! the last periods of each T/R sequence.  When a period brings no decode there, the mean
! of the last 2, 4, 8 spectrograms is decoded like a single one (a nested call with
! deep_k > 1).  Between periods the signal moves by the change of the Doppler shift, so
! each spectrogram is shifted by what its host said about that period (dub2_set_offsets):
!   off    what the receiving station itself adds - its own Doppler shift less any CAT correction
!   offdx  the other station's Doppler shift, when its locator is known (zero otherwise)
! Two guesses about the other station are tried: it keeps its signal at a constant frequency
! on the Moon (off alone), or it transmits on a fixed frequency (off + offdx).
  integer, parameter :: NDEEPMAX=8
  type deep_store
     integer :: n=0                         !Periods stored; slot 1 is the newest
     integer :: key(5)=-1
     real :: off(NDEEPMAX)=0.,offdx(NDEEPMAX)=0.
     real, allocatable :: s(:,:,:)          !(bin of the window, time step, slot)
     integer(c_int16_t), allocatable :: w(:,:)   !Submode A: the audio of those periods (sample, slot) - fill_coh_avg
  end type deep_store
  type(deep_store), save :: deep(0:1)
  real, allocatable, save :: deep_s(:,:)    !The mean handed to the nested call
  integer, save :: deep_k=1,deep_ia=0,deep_ib=0
  integer, save :: deep_sh(NDEEPMAX)=0      !Bins by which each of the deep_k periods of the mean was shifted
  real, parameter :: QLOW=0.884          !(measured on noise alone)
  real, parameter :: BLURSC=0.45            !Submode B, blurred pass: the scale of a cell's likelihood
  real, save :: blursc_now=BLURSC           !(the one of the trial being decoded; DUB2_BLURSC<m> calibrates it)
  real, parameter :: BLURZB=1.2             !Submodes A, B: least excess power for the blurred pass, under 120 s (noise: under it in 25 periods of 30). From 120 s it runs always (dev37x: at 1.2 the gate kept it shut on 10 of 30 300B signals at 5 Hz, 2 dB over the threshold; always, 300B gained 1.1-2.2 dB, 120B 0.3-0.6, 15-60 s nothing for 2-4 times the time of an empty period)
  real, parameter :: BLURZ2=2.0, BLURZ4=4.0, CROWDZ=3.0   !Blurred pass: least excess power (sigmas) for m=2, for m=4 and 8
  logical, save :: blur_on=.false.          !The nested call decodes spectra averaged over frequency
! The late pass of DUB-HF (dub33).  A band full of stations that overlap comes free layer by
! layer: a hundred stations 25 Hz apart gave 168 of 200 in the budget - 0.9 s, the gap before
! the next transmission - and 193 in 9 s (FT8 takes 7 s over them).  So when the time is up
! while every pass still brings new stations, dub2_rx returns what it has, in time as before,
! with dub2_more set; the caller shows those decodes, sets dub2_late to their number and calls
! again with the same arguments (DUB2_TLATE seconds at most; dub2_late is that number plus one,
! so that a late pass after no decode at all - the accumulation of submode A - is one too):
! that call only goes on taking the decoded stations out of the audio and decoding what is
! left, into the next period, as the FT8 decoder does.  (DUB2_NOLATE in the environment: off.)
  logical, save :: dub2_more=.false.
! The early decode (lib/dub/dub_decode.f90 dub_early_set): samples of the period received (0: all
! of it); the time it must be over by (dub_elapsed).
  integer, save :: dub2_navail=0
  real, save :: dub2_hard=1.e30
  real, save :: dub2_blurend=1.e30          !(the end of the blurred pass of an early decode, dub_elapsed)
  real, parameter :: EARLYMAIN=0.4          !The part of an early decode's time its main search gets
  integer, save :: dub2_late=0
  real, parameter :: DUB2_TLATE=5.0
  complex, allocatable, save :: zdr(:)      !drift_pass: the period as an analytic signal (saved: four2a keys its plans on the address)
  logical, save :: sub_on=.false.           !The nested call decodes audio with the decoded stations taken out
  real, save :: deep_off=0.,deep_offdx=0.   !For the period about to be decoded

  interface
     integer(c_int) function dub_gpu_on() bind(C,name='dub_gpu_on')
       import c_int
     end function dub_gpu_on
     integer(c_int) function dub_gpu_check() bind(C,name='dub_gpu_check')
       import c_int
     end function dub_gpu_check
     subroutine dub_gpu_fail() bind(C,name='dub_gpu_fail')
     end subroutine dub_gpu_fail
     integer(c_int) function dub_gpu_sync_maps(nb0,nb,nfr,nj,ndr,ndat,npil,drpen,logw,cp,dio,pio,drow,  &
          npass,pass,nwin,win,metr,idr,metx,idx) bind(C,name='dub_gpu_sync_maps')
       import c_int, c_float
       integer(c_int), value :: nb0,nb,nfr,nj,ndr,ndat,npil,npass,nwin
       real(c_float), value :: drpen
       real(c_float), intent(in) :: logw(*),cp(*)
       integer(c_int), intent(in) :: dio(*),pio(*),drow(*),pass(*),win(*)
       real(c_float), intent(inout) :: metr(*),metx(*)
       integer(c_int), intent(inout) :: idr(*),idx(*)
     end function dub_gpu_sync_maps
     subroutine dub2_enc(msg,tones,nvar) bind(C,name='dub2_enc')
       import c_int
       integer(c_int), intent(in) :: msg(*),nvar
       integer(c_int), intent(out) :: tones(*)
     end subroutine dub2_enc
     subroutine dub2_set_deadline(seconds) bind(C,name='dub2_set_deadline')
       import c_float
       real(c_float), intent(in) :: seconds
     end subroutine dub2_set_deadline
     subroutine dub2_dec(dens,nvar,tau,budget,apn,apval,msg,metric,ok) bind(C,name='dub2_dec')
       import c_int, c_float
       real(c_float), intent(in) :: dens(*), tau
       integer(c_int), intent(in) :: nvar,budget,apn(*),apval(*)
       integer(c_int), intent(out) :: msg(*), ok
       real(c_float), intent(out) :: metric
     end subroutine dub2_dec
     subroutine dub2_decr(dens,nvar,tau,budget,nrand,apn,apval,msg,metric,ok) bind(C,name='dub2_decr')
       import c_int, c_float
       real(c_float), intent(in) :: dens(*), tau
       integer(c_int), intent(in) :: nvar,budget,nrand,apn(*),apval(*)
       integer(c_int), intent(out) :: msg(*), ok
       real(c_float), intent(out) :: metric
     end subroutine dub2_decr
  end interface

contains

  subroutine dub2_set_offsets(off,offdx)
! Frequency offsets (Hz) of the period about to be decoded, for the alignment of periods.
    real, intent(in) :: off,offdx
    deep_off=off
    deep_offdx=offdx
  end subroutine dub2_set_offsets

  subroutine dub2_clear_avg
    deep(0)%n=0
    deep(1)%n=0
! Forget the periods stored for averaging (Clear Avg, new decoder, new QSO).
    avg(0:1)%n=0
  end subroutine dub2_clear_avg

  pure integer function dub2_variant(mode_dub)
    integer, intent(in) :: mode_dub
    dub2_variant=4
! (dub37: submode B is the frame of A with its tones DUB2_BMULT symbol rates apart - a little
! narrower than Q65-B at every period; nvar=4 is no longer selected by any letter)
    if(mode_dub.eq.1 .or. mode_dub.eq.2) dub2_variant=5
    if(mode_dub.eq.8192) dub2_variant=6    !Letter N: 50 Hz
    if(mode_dub.eq.4096) dub2_variant=7    !Letter M: 40 Hz
  end function dub2_variant

  pure integer function dub2_nsym(nvar)
    integer, intent(in) :: nvar
    dub2_nsym=23*nvar
    if(nvar.eq.3) dub2_nsym=28
    if(nvar.eq.4) dub2_nsym=56
    if(nvar.eq.5) dub2_nsym=32
    if(nvar.eq.6) dub2_nsym=40
    if(nvar.eq.7) dub2_nsym=32
  end function dub2_nsym

  pure integer function dub2_ntones(nvar)
    integer, intent(in) :: nvar
    dub2_ntones=DUB2_Q
    if(nvar.ge.3) dub2_ntones=256
    if(nvar.eq.5) dub2_ntones=64
    if(nvar.ge.6) dub2_ntones=16
  end function dub2_ntones

  pure integer function dub2_kmult(ntrperiod,mode_dub)
! Tone spacing of the A frame (letters A and B) in symbol rates.  The Moon's spread is a property of
! the band, not of the period (the operator's measurements, dub37: A up to 5 Hz, B up to 13 Hz), and
! tones about half of the largest spread apart hold it: A 30 s at 5 Hz +0.5 dB, 60 s +1.7, 120 s
! +3.1, 300 s +9.3 against tones one symbol rate apart, B 120 s at 13 Hz +1.0, 300 s +2.8; the
! steady signal loses 0-0.4 dB (bench/keep34/fdesign.py: energy reading, alignment known).  Where
! the period's own spacing is near that already, it stays.  nsps/k is a multiple of 320 (fill_coh).
!   A: 160 / 160 / 160 / 200 / 160 Hz wide at 15 / 30 / 60 / 120 / 300 s
!   B: 800 / 400 / 200 / 400 / 480 Hz
    integer, intent(in) :: ntrperiod,mode_dub
    integer i
    integer, parameter :: KA(5)=[1,2,4,11,23], KB(5)=[5,5,5,22,69]
    dub2_kmult=1
    i=1
    if(ntrperiod.ge.30) i=2
    if(ntrperiod.ge.60) i=3
    if(ntrperiod.ge.120) i=4
    if(ntrperiod.ge.300) i=5
    if(mode_dub.eq.1) dub2_kmult=KA(i)
    if(mode_dub.eq.2) dub2_kmult=KB(i)
  end function dub2_kmult

  pure real function dub2_spacing(ntrperiod,mode_dub)
! Tone spacing, Hz
    integer, intent(in) :: ntrperiod,mode_dub
    if(dub2_variant(mode_dub).ge.5) then
       dub2_spacing=12000.0/dub2_nsps(ntrperiod,dub2_variant(mode_dub))
       if(mode_dub.le.2) dub2_spacing=dub2_kmult(ntrperiod,mode_dub)*dub2_spacing
    else if(dub2_variant(mode_dub).ge.3) then
       dub2_spacing=mode_dub*12000.0/dub2_nsps(ntrperiod,3)
    else
       dub2_spacing=mode_dub*12000.0/dub2_nsps(ntrperiod,1)
    endif
  end function dub2_spacing

  pure real function dub2_bw(ntrperiod,mode_dub)
! Width of the signal, Hz
    integer, intent(in) :: ntrperiod,mode_dub
    dub2_bw=dub2_ntones(dub2_variant(mode_dub))*dub2_spacing(ntrperiod,mode_dub)
  end function dub2_bw

  pure integer function dub2_nsps(ntrperiod,nvar)
! Samples per symbol at 12000 Hz. Frames of 12.9, 25.8, 51.5, 112.7 and 294.4 s.
    integer, intent(in) :: ntrperiod,nvar
    if(nvar.ge.6) then                     !Frames of 12.8 s in 15 s, in proportion for longer periods
       dub2_nsps=merge(3840,4800,nvar.eq.6)*(ntrperiod/15)
       return
    endif
    dub2_nsps=13440
    if(ntrperiod.eq.15) dub2_nsps=6720
    if(ntrperiod.eq.60) dub2_nsps=26880
    if(ntrperiod.eq.120) dub2_nsps=58800
    if(ntrperiod.eq.300) dub2_nsps=153600
    if(nvar.eq.5) then                     !32 symbols: frames of 12.8, 25.6, 51.2, 112.6, 294.4 s
       dub2_nsps=9600
       if(ntrperiod.eq.15) dub2_nsps=4800
       if(ntrperiod.eq.60) dub2_nsps=19200
       if(ntrperiod.eq.120) dub2_nsps=42240
       if(ntrperiod.eq.300) dub2_nsps=110400
       return
    endif
    if(nvar.ge.3) then                     !28 symbols in the same frame time (all divisible by 16)
       dub2_nsps=11040
       if(ntrperiod.eq.15) dub2_nsps=5520
       if(ntrperiod.eq.60) dub2_nsps=22080
       if(ntrperiod.eq.120) dub2_nsps=48304
       if(ntrperiod.eq.300) dub2_nsps=126176
       if(nvar.eq.4) dub2_nsps=dub2_nsps/2
       return
    endif
    dub2_nsps=dub2_nsps/nvar
  end function dub2_nsps

  pure logical function dub_is_v2(ntrperiod,mode_dub)
! The 1024-tone frames are used whenever they fit in 2 kHz; wider tone spacings
! (large Doppler spread, microwave bands) keep the 64-tone DUB1 frame.
    integer, intent(in) :: ntrperiod,mode_dub
! Submodes A and B.  The letters after them are the 64-tone frames, which do better once the
! Doppler spread is several tone spacings (10 Hz and more).
    dub_is_v2=mode_dub.le.2 .and. dub2_bw(ntrperiod,mode_dub).le.2000.0
    if(mode_dub.eq.4096 .or. mode_dub.eq.8192) dub_is_v2=.true.
  end function dub_is_v2

  pure integer function gfmul(a,b,nf)
! Product in GF(1024), primitive polynomial x^10 + x^3 + 1, or for nf=2 in GF(256),
! x^8 + x^4 + x^3 + x^2 + 1 (as in dub2_codec.c).
    integer, intent(in) :: a,b,nf
    integer x,y
    x=a
    y=b
    gfmul=0
    do while(y.ne.0)
       if(iand(y,1).ne.0) gfmul=ieor(gfmul,x)
       y=ishft(y,-1)
       x=ishft(x,1)
       if(nf.eq.1 .and. iand(x,1024).ne.0) x=ieor(x,1033)
       if(nf.eq.2 .and. iand(x,256).ne.0) x=ieor(x,285)
       if(nf.eq.3 .and. iand(x,64).ne.0) x=ieor(x,67)      !x^6 + x + 1
    enddo
  end function gfmul

  subroutine init_maps
! Tables of the tone scrambling; safe to call from several threads.
    integer c,k
!$omp critical(dub2_maps)
    if(.not.maps_ready) then
       do k=1,DUB2_NMAX
          do c=0,DUB2_Q-1
             tmap(c,k,1)=ieor(gfmul(c,smul(k),1),scramble(k))
             imap(tmap(c,k,1),k,1)=c
             tmap(c,k,4)=c                    !The narrow frames: a tone is half of a scrambled code symbol
             imap(c,k,4)=c
          enddo
          do c=0,255                           !GF(256): the low eight bits of the same tables
             tmap(c,k,2)=ieor(gfmul(c,iand(smul(k),255),2),iand(scramble(k),255))
             imap(tmap(c,k,2),k,2)=c
          enddo
          do c=0,63                            !GF(64): the low six bits (a multiplier must not be zero)
             tmap(c,k,3)=ieor(gfmul(c,merge(37,iand(smul(k),63),iand(smul(k),63).eq.0),3),iand(scramble(k),63))
             imap(tmap(c,k,3),k,3)=c
          enddo
       enddo
       maps_ready=.true.
    endif
!$omp end critical(dub2_maps)
  end subroutine init_maps

  pure subroutine check2(bits)
! Two check bits over the 78 payload bits.
    integer, intent(inout) :: bits(80)
    integer i,h
    h=0
    do i=1,78
       h=h + (mod(i,3)+1)*bits(i)
    enddo
    h=mod(h,4)
    bits(79)=h/2
    bits(80)=mod(h,2)
  end subroutine check2

  subroutine dub2_gen(c77,iflag,nvar,itone)
! 77-bit message + flag bit -> itone(1:23*nvar), tone numbers 0..1023.
    character(len=77), intent(in) :: c77
    integer, intent(in) :: iflag,nvar
    integer, intent(out) :: itone(*)
    integer(c_int) :: msg(DUB2_K),tones(DUB2_NMAX)
    integer bits(80),i,j,k,mb,nf,ndat,c

    mb=10                                  !Bits per code symbol
    nf=1
    ndat=20*nvar
    if(nvar.ge.3) then
       mb=8
       nf=2
       ndat=25*(nvar-2)
    endif
    if(nvar.eq.5) then
       mb=6
       nf=3
       ndat=29
    endif
    if(nvar.ge.6) then
       mb=8
       nf=4
       ndat=merge(36,28,nvar.eq.6)
    endif
    do i=1,77
       bits(i)=merge(1,0,c77(i:i).eq.'1')
    enddo
    bits(78)=iand(iflag,1)
    call check2(bits)
    do i=1,80/mb
       msg(i)=0
       do j=1,mb
          msg(i)=2*msg(i) + bits(mb*(i-1)+j)
       enddo
    enddo
    call dub2_enc(msg,tones,nvar)
    call init_maps
    if(nvar.ge.6) then                     !Code symbol k -> data symbols 2k-1 (high four bits) and 2k
       do k=ndat/2,1,-1
          c=tmap(tones(k),k,2)
          tones(2*k-1)=c/16
          tones(2*k)=iand(c,15)
       enddo
    else
    do k=1,ndat
       tones(k)=tmap(tones(k),k,nf)
    enddo
    endif
    j=1
    k=0
    do i=1,dub2_nsym(nvar)
       if(any(ipilot(:,nvar).eq.i)) then
          itone(i)=ptone(j,nvar)
          j=j+1
       else
          k=k+1
          itone(i)=tones(k)
       endif
    enddo
  end subroutine dub2_gen

  elemental real function logi0(a)
! ln I0(a), Abramowitz & Stegun 9.8.1-2.
    real, intent(in) :: a
    real t
    if(a.lt.3.75) then
       t=(a/3.75)**2
       logi0=log(1.0+t*(3.5156229+t*(3.0899424+t*(1.2067492+t*(0.2659732+     &
            t*(0.0360768+t*0.0045813))))))
    else
       t=3.75/a
       logi0=a - 0.5*log(a) + log(0.39894228+t*(0.01328592+t*(0.00225319+     &
            t*(-0.00157565+t*(0.00916281+t*(-0.02057706+t*(0.02635537+        &
            t*(-0.01647633+t*0.00392377))))))))
    endif
  end function logi0

  recursive subroutine dub2_rx(iwave,ntrperiod,mode_dub,nfa,nfb,ndepth,max_drift,nfqso,ntol,nlist,lc77,  &
       nap,apc77,iseq,lavg,lclear,lnew,maxdec,ndec,c77s,iflags,idecs,nuseds,dts,f0s,snrs)
! Find and decode every DUB2 signal lying between nfa and nfb Hz.
! max_drift     largest frequency drift over the frame to search, Hz (0: none)
! lc77(1:nlist) messages expected near nfqso +/- ntol (QSO partner known).  Each is
!               tried as a whole at every time and frequency of that window, which
!               needs far less signal than a blind decode; returned with idecs=3.
! apc77(1:nap)  messages whose first 29 bits (first callsign: MyCall, CQ) are
!               assumed when a blind decode fails; returned with idecs=1.
! iseq,lavg     T/R sequence (0 even, 1 odd) and "average over periods" switch;
!               lclear forgets the stored periods; lnew is false when the same audio is
!               decoded again, so that it is not stored twice.  nuseds = periods used.
    integer(c_int16_t), intent(in) :: iwave(*)
    integer, intent(in) :: ntrperiod,mode_dub,nfa,nfb,ndepth,max_drift,nfqso,ntol,nlist,nap,iseq,maxdec
    logical, intent(in) :: lavg,lclear,lnew
    character(len=77), intent(in) :: lc77(*),apc77(*)
    integer, intent(inout) :: ndec,iflags(maxdec),idecs(maxdec),nuseds(maxdec)   !(in: only in the late pass)
    character(len=77), intent(inout) :: c77s(maxdec)
    real, intent(inout) :: dts(maxdec),f0s(maxdec),snrs(maxdec)
    logical submore                            !The last pass of sub_pass still brought new stations
    real tslice
    integer nresume,nlate                      !Decodes the late pass starts with

! Channel models: 1 = steady signal; 2-4 = Rayleigh fading with the symbol energy
! split between the bins at -1/Ts, 0, +1/Ts as (0,1,0), (.15,.7,.15), (.25,.5,.25).
! The decoder also tries two neural likelihoods (lib/dub/dub2_nn.f90), trained on
! small and on large Doppler spread, as models NMODEL+1 and NMODEL+2.
    integer, parameter :: NMODEL=4, NNN=2, MAXCAND=160
    real, parameter :: gmod(NMODEL)=[7.0,9.0,10.0,11.0]
    real, parameter :: pside(NMODEL)=[0.0,0.0,0.15,0.25]
    integer, parameter :: msync(2)=[1,3]              !Models used to build the candidate list
    real, allocatable :: sblur(:,:)
    real, allocatable :: nlev(:)                 !Noise level of every bin, in the units of the raw spectra
    integer blur_ia
    real blur_z                                !Excess power at the QSO frequency, in sigmas
    real crowd_z                               !The same anywhere in the decoded band (see try)
    real crowdthr
    real, allocatable :: s(:,:),cp(:,:,:),crow(:),logw(:,:),met(:,:),metd(:,:),metw(:,:),base(:),sm(:)
    logical(1), allocatable :: lcar(:,:)
    real, allocatable :: llnow(:,:,:,:),lsum(:,:),xbest(:),xcl(:,:),spad(:,:),ctab(:,:)
    real, allocatable :: s0(:,:)                 !The spectra before anything was erased: for the frame network
    integer, allocatable :: ltone(:,:),idr(:,:),ibest(:),bbest(:),dbest(:),icl(:,:),dcl(:,:)
    integer, parameter :: NLCOH=64             !Submode A: cells of the window that get the coherent list test
    real qlc(NLCOH),densl(0:63,DUB2_NMAX,1)
    integer jlc(NLCOH),blc(NLCOH),nlc
    complex dnl(0:63,DUB2_NSYMMAX,1)
    integer dl,idl,ihl,iol,iomax
    real metlim
    logical nolistdrift
    real(8), allocatable :: cs(:)
    real :: dens(0:DUB2_Q-1,DUB2_NMAX),cw0(NMODEL),cw1(NMODEL)
    integer :: cj(MAXCAND),cb(MAXCAND),cd(MAXCAND),lj(MAXCAND,2),lb(MAXCAND,2),ld(MAXCAND,2),nl(2)
    integer :: wj(NAC,2),wb(NAC,2),wd(NAC,2),nw(2)
    integer :: idata(DUB2_NMAX),bits(80),bloc(80),cbits(80,MAXCAND),cdec(MAXCAND),itone(DUB2_NSYMMAX)
    integer :: cmod(MAXCAND),nmod,ip,impair,illp,iclp
    integer, parameter :: COH_NAK=4, COH_NRA=2
    integer, parameter :: APK(COH_NAK)=[1,8,15,22]   !The data symbols that carry the first callsign (dub2_codec.c, sys_a)
    integer tap(COH_NAK)
    logical nocoha,lapw,lapc
    logical lcavg                              !The nested call of deep_pass in submode A: fill_coh_avg
    integer, parameter :: NCAVG=8              !... on this many candidates
    logical nocohw                             !DUB2_NOCOHW in the environment: fill_coh in the order of the list (comparisons)
    integer ipa,ii
    real, allocatable :: meta(:,:)
    real xl,xlbest,xltau,cohlst                             !Best expected message of the pair model, its candidate
    logical nosecond                           !DUB2_NOSECOND: no second look at a decoded alignment (comparisons)
    logical nopair                             !DUB2_NOPAIR in the environment: no pair model (comparisons)
    integer npairl                             !DUB2_PAIRL=2: the pair without its neighbours (comparisons)
    real gpair                                 !Signal to noise per symbol the pair model assumes (DUB2_PAIRG)
    real taupair                               !Threshold of the pair model, bits (DUB2_PAIRTAU)
    integer npairh                             !DUB2_PAIRH=1: the alignment by its first score alone (comparisons)
    integer npairf                             !DUB2_PAIRF: 0 no fading pair model, else symbols either side in its reference + 1
    real gfade                                 !Signal to noise per symbol the fading pair model assumes (DUB2_PAIRFG)
    real :: densf(0:DUB2_Q-1,DUB2_NMAX),densg(0:DUB2_Q-1,DUB2_NMAX)
    real :: densc(0:DUB2_Q-1,DUB2_NMAX,2)      !Two stations in one place, each by its phase (fill_pairs)
    logical lcoh,nocoh                         !... there is a signal strong enough for that; DUB2_NOCOH
    real cohmin                                !... amplitude over noise it takes (DUB2_COHMIN)
    integer nwtop,ipermc(MAXCAND)                    !Submode A: the first candidates of the QSO window, the order of the candidates for fill_coh
    integer nxfirst,nxtop,iperm(MAXCAND)             !Order of the candidates for the pair model (DUB2_XFIRST)
    integer npairb                             !Search budget of the pair model, times that of the others (DUB2_PAIRB)
    integer npairw                             !Symbols either side of a pair in its phase reference (fill_pairs)
    integer, parameter :: NKPAIR=6             !Tones of a neighbouring symbol taken for possible (fill_pairs)
    integer imcoh                              !Submode A: the model of fill_coh, 0 none
    logical noacoh                             !DUB2_NOACOH in the environment: without it (comparisons)
    real gcoh                                  !Signal to noise per symbol fill_coh assumes (DUB2_COHG)
    real taucoh                                !Its threshold, bits (DUB2_COHTAU)
    integer ncohw                              !Symbols either side in its phase reference (DUB2_COHW)
    integer, parameter :: MAXCOHN=12, MAXCOHL=2*MAXCOHN+COH_NRA   !(likelihoods: the a-priori ranks, and the others read with the callsign)
    integer, parameter :: COH_NZ=320            !fill_coh: samples per symbol after the mixer,
    integer ckm,czs                            !fill_coh, submode B: tone spacing in symbol rates; samples of z per symbol
    integer cnt                                !fill_coh: turns of a window position (4; submode B: 20, two samples apart)
    real cohxb                                 !and what the alignments more cost an expected message, bits (0)
    real crat                                  !and the part of a fifth of its symbol the COH_NZ samples cover (1; 120 s: 0.985)
    integer, parameter :: COH_NOF=11            !windows 8 samples apart (each turned to four positions),
    integer, parameter :: COH_NSH=3             !whole tones either side of the candidate
    integer ncohb                              !Search budget of a decode of fill_coh (DUB2_COHB)
    real apg                                   !fill_coh, a rank of the a-priori callsign: the amplitude the known symbols give, times this (DUB2_APG)
    integer ncohab,ncohar                      !The same two of its decodes with an a-priori callsign (DUB2_COHAB, DUB2_COHAR)
    integer ncohi                              !Passes of fill_coh with the phase reference (DUB2_COHI)
    integer ncohr                              !Information sets drawn at random in its decodes (DUB2_COHR)
    real cohd                                  !What a drift of half a search step costs fill_coh's sum, as a fraction (DUB2_COHD)
    integer ncohf,ncohfw                       !fill_coh in fading: alignments decoded (DUB2_COHF), symbols either side in the reference (DUB2_COHFW)
    integer ncohfm,ncohfi                      !fill_coh in fading: 1 the neighbours' tones summed over (DUB2_COHFM), passes with expected amplitudes after it (DUB2_COHFI)
    real cohsub,cohver                         !fill_coh: a word this many bits under its threshold is looked for (DUB2_COHSUB) and kept if coh_verify gives it the threshold and this (DUB2_COHVER)
    complex, allocatable :: dnr(:,:,:)         !... the amplitudes of its alignments
    integer gtv(DUB2_NSYMMAX)
    character(len=77) :: c77v
    real vsc
    integer ncohs                              !Its first reference: 0 the strongest tones of the two neighbours, 1 what the symbols around say one by one (DUB2_COHS)
    real cohk                                  !How far its likelihoods are trusted (DUB2_COHK)
    integer(8) tkc0,tkc1,tkcf,tkct             !Debugging: time in fill_coh and in its decodes
    integer ncfc
    integer ncohn,icr                          !Alignments of fill_coh that are decoded, best first (DUB2_COHN)
    real :: densr(0:63,DUB2_NMAX,MAXCOHL)      !... their densities
    integer :: eb(maxdec),ej(maxdec),ed(maxdec)      !Alignment of every decode, for erasing it
! (48: overlapping stations come free one after another from the edges of a crowd inwards, a
! station or two per round; the rounds after the first are cheap, see wlo/whi)
    integer, parameter :: NROUND=48            !Search rounds at full depth (twelve otherwise); time ends them sooner
    logical nn3only
    integer, parameter :: NWINC=80              !Alignments of the QSO window (per sync model): room for ...
    integer nwc                                 !... those taken: 3, always tried; submode A more, for fill_coh (DUB2_COHC)
    real spyf,spyt,spym                         !DUB2_SPY (debugging)
    integer kb(NWINC,2),kj(NWINC,2),kd(NWINC,2),nkw(2)
    logical nowin                              !DUB2_NOWIN in the environment: no window candidates (a test)
    integer iwx                                !First of the candidates that get the cheap tests only
    logical aponly
    integer nn3                                !1 when the frame network is one of the models (nvar=5)
    integer, parameter :: NEXT=3               !Candidates per sync model from the wrong-clock range
    integer jn1,jn2,nxt(2),xtb(4*NEXT,2),xtj(4*NEXT,2),xtd(4*NEXT,2)
    integer, parameter :: NSTR=40              !Candidates per sync model from the stripes (DUB-HF)
    integer nst(2),stb(NSTR,2),stj(NSTR,2),std(NSTR,2),nmain,nstripe
    logical nostripe
    logical lext,lextnew                       !The second stage is on; this round is its first
    logical lb2                                !Submode B: the second stage runs past the budget
    logical lwx,nowx                           !Round 1 searches the second stage's ranges in the QSO window; DUB2_NOWX (a test)
    integer xw1,xw2,i3w                        !Bins whose spectra that search needs; top of a window row
    real tsync1                                !Seconds the first sync maps took
    real, allocatable :: metxr(:,:,:)            !Sync maps of the wide drift range (as metr)
    integer, allocatable :: idxr(:,:,:)
    integer jfs
    integer ndrfull,jf1,jf2                    !Drift steps searched at every start time; time range of frame_metric
! GPU (DUBX dub39, lib/dub/dub_gpu.c): the drift passes of a sync map are recorded (drift_map with
! lgrec) and computed in one go by the video card, bit for bit as frame_metric + drift_map do it.
    logical lgrec,lgok,lgchk
    integer ngp,ngw,ngwl
    integer, allocatable :: gpass(:,:),gwin(:,:),gi(:,:),gxi(:,:)
    real, allocatable :: gm(:,:),gx(:,:)
    real tgeq                                  !Seconds the CPU would have needed on top of what the GPU took (gpu_sync)
    real tcal                                  !Seconds the CPU took for the first map of the first round (-1: not timed yet)
    integer ncal                               !... and the number of its passes
    real, parameter :: TGPUMIN=0.015           !What the CPU finishes in less than this is not worth the transfer to the GPU
    integer nfr0,npre,npost                    !Time steps recorded; noise-level steps before and after
    integer ncwmax                             !Carrier slopes tried, quarter-bins per symbol (on_carrier)
    integer, parameter :: NNEAR=3*PAD          !Candidates of one round are at least this far apart in frequency
    integer iround,nbefore,nrounds,nerased,n1,n2,ehw(maxdec)
    real, allocatable :: metr(:,:,:)             !Sync maps before deplateau, per sync model: kept between rounds
    integer, allocatable :: idrr(:,:,:)
    logical(1), allocatable :: lwin(:)
    integer nwin,wlo(maxdec+1),whi(maxdec+1),iw,nfresh,i1w,i2w
    logical nnsdone(maxdec)                   !nnshadow has looked under this frame
    real shlast(maxdec)                       !Shadow score of each frame when it last gave nothing
    integer, parameter :: MAXBOOST=12           !Decodes per period given extra work in a crowd (see try)
    integer nboost
    logical ldebug2,shadowed,oldfloor,nojoint
    integer kfl,nfl
    character(len=8) envd
    integer(8) :: tick0,tick,trate               !Clock at the start: a pile-up must not hold up the period
    real tlim,tbud,tres
    integer npad
    integer(c_int) :: apn(DUB2_K),apval(MAXT,DUB2_K,2),noap(DUB2_K)
    integer nvar,nsym,ndat,npil,nsps,nfft,hop,npts,nfr,stride,ia,ib,nb,nb0,j0max,ncand,nc,ndeep,ndr
    integer nq,mb,nf                       !Tones, bits per code symbol, field (1 GF(1024), 2 GF(256))
    integer i,j,k,n,r,b,ic,ipass,im,isync,ibudget,jb(2),i1,i2,id,ih,ja,jc,je,nper
    integer b1,b2,jl,bl,il,jp,key(5),nth,it,j0
!$  integer omp_get_max_threads,omp_get_thread_num
    real df,tnom,gam,ts,w,x,xp,wbest,taul,taud,gs
    logical near,ok,inwin
    logical learly                             !The early decode (dub2_navail)
    integer nfrfull

    nresume=0
    if(.not.sub_on .and. .not.blur_on .and. deep_k.eq.1) then
       nresume=dub2_late
       if(nresume.gt.0) ndec=nresume-1
       dub2_late=0
       dub2_more=.false.
    endif
    if(nresume.eq.0) ndec=0
    lgrec=.false.
    tgeq=0.
    tcal=-1.
    call system_clock(tick0,trate)
    call get_environment_variable('DUB2_DEBUG',envd,status=i)
    ldebug2=i.eq.0
    call get_environment_variable('DUB2_OLDFLOOR',envd,status=i)   !(comparisons: the floor of dub27)
    oldfloor=i.eq.0
    call get_environment_variable('DUB2_NOJOINT',envd,status=i)    !(comparisons: no joint clock and drift)
    nojoint=i.eq.0
    if(lclear) call dub2_clear_avg
    call init_maps
    nvar=dub2_variant(mode_dub)
    nsym=dub2_nsym(nvar)
    ndat=20*nvar
    npil=3*nvar
    nq=DUB2_Q
    mb=10
    nf=1
    if(nvar.ge.3) then
       ndat=25*(nvar-2)
       npil=3*(nvar-2)
       nq=256
       mb=8
       nf=2
    endif
    if(nvar.eq.5) then
       ndat=29
       npil=3
       nq=64
       mb=6
       nf=3
    endif
    if(nvar.ge.6) then
       ndat=merge(36,28,nvar.eq.6)
       npil=4
       nq=16
       mb=8
       nf=4
    endif
! The frame network (dub2_nn3: nn-kit/dubnn64x.py trains it, gen_nn3.py writes it): the 64-tone
! frame only; DUB2_NN3=0 in the environment switches it off, =2 uses it alone.
! For one station alone it adds nothing - at the threshold the frames that fail do not hold
! the information (their true codeword scores 45-63 bits where 68 or 96 are needed): 44 of 60
! at -26.5 dB with and without it.  What it was trained for is other stations on top of the
! wanted one: the formulas take the strongest cell of a symbol for the tone, whoever sent it;
! the network also sees the cells at the same frequency a quarter, a half and three quarters of
! a symbol earlier and later, and a tone that started at another moment looks different there.
! Measured against the dub16 search on the same files (sim/regress17.sh): 50 stations 50 Hz
! apart 100/100 (77), four callers within 5 Hz at -22 dB 45/80 (16), six within 52 Hz at
! -20 dB 45/120 (19), a -25 dB station 2.5 Hz from a -16 dB one 15/20 (6).  70-120 ms a period.
    call get_environment_variable('DUB2_NOWIN',envd,status=i)
    nowin=i.eq.0
    call get_environment_variable('DUB2_NOWX',envd,status=i)
    nowx=i.eq.0
    call get_environment_variable('DUB2_NOPAIR',envd,status=i)
    nopair=i.eq.0
    call get_environment_variable('DUB2_NOACOH',envd,status=i)
    noacoh=i.eq.0
    gcoh=3.5
    call get_environment_variable('DUB2_COHG',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) gcoh
    taucoh=TAU
    call get_environment_variable('DUB2_COHTAU',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) taucoh
    ncohn=4
    call get_environment_variable('DUB2_COHN',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) ncohn
    ncohn=max(1,min(ncohn,MAXCOHN-COH_NRA))        !(dnr holds the ranks of the callsign too)
    nwc=3
    if(nvar.eq.5 .and. .not.noacoh) then
       nwc=24
       call get_environment_variable('DUB2_COHC',envd,status=i)
       if(i.eq.0) read(envd,*,iostat=i) nwc
       nwc=max(3,min(nwc,NWINC))
    endif
    cohk=1.0
    call get_environment_variable('DUB2_COHK',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) cohk
    ncohi=2
    call get_environment_variable('DUB2_COHI',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) ncohi
    cohd=0.2
    call get_environment_variable('DUB2_COHD',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) cohd
    ncohf=2
    call get_environment_variable('DUB2_COHF',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) ncohf
    ncohfw=1
    call get_environment_variable('DUB2_COHFW',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) ncohfw
    ncohfm=1
    call get_environment_variable('DUB2_COHFM',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) ncohfm
    ncohfi=0
    call get_environment_variable('DUB2_COHFI',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) ncohfi
    cohsub=20.0
    call get_environment_variable('DUB2_COHSUB',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) cohsub
    cohver=0.0
    call get_environment_variable('DUB2_COHVER',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) cohver
    call get_environment_variable('DUB2_NOCOHA',envd,status=i)
    nocoha=i.eq.0
    call get_environment_variable('DUB2_NOCOHW',envd,status=i)
    nocohw=i.eq.0
    cohlst=0.0
    call get_environment_variable('DUB2_COHLST',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) cohlst
    ncohs=1
    call get_environment_variable('DUB2_COHS',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) ncohs
    ncohr=4000
    call get_environment_variable('DUB2_COHR',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) ncohr
    apg=0.7
    call get_environment_variable('DUB2_APG',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) apg
    ncohab=5000
    call get_environment_variable('DUB2_COHAB',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) ncohab
    ncohar=-4000
    call get_environment_variable('DUB2_COHAR',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) ncohar
    ncohb=30000
    call get_environment_variable('DUB2_COHB',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) ncohb
    ncohw=8
    call get_environment_variable('DUB2_COHW',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) ncohw
    call get_environment_variable('DUB2_NOSECOND',envd,status=i)
    nosecond=i.eq.0
! (3.0: the level of a signal at the threshold, -24 dB.  With the 7.0 of the symbol models the
! true message scored 96 bits in 18 of 30 files at -23.5 dB, with 3.0 in 23: a model that expects
! a stronger signal than there is trusts the noise too much)
    gpair=3.0
    call get_environment_variable('DUB2_PAIRG',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) gpair
! (two of the 80 bits are check bits, verified after the decode: 94 leaves the 16 bits of margin)
    taupair=TAU-2.0
    call get_environment_variable('DUB2_PAIRTAU',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) taupair
    npairb=1
    nxfirst=1
    nxtop=6
    call get_environment_variable('DUB2_XTOP',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) nxtop
    call get_environment_variable('DUB2_NOCOH',envd,status=i)
    nocoh=i.eq.0
    cohmin=3.5
    call get_environment_variable('DUB2_COHMIN',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) cohmin
    call get_environment_variable('DUB2_XFIRST',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) nxfirst
    npairf=2
    call get_environment_variable('DUB2_PAIRF',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) npairf
    gfade=7.0
    call get_environment_variable('DUB2_PAIRFG',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) gfade
    call get_environment_variable('DUB2_PAIRB',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) npairb
    npairl=4
    npairw=4
    npairh=6
    call get_environment_variable('DUB2_PAIRH',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) npairh
    call get_environment_variable('DUB2_PAIRW',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) npairw
    call get_environment_variable('DUB2_PAIRL',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) npairl
    nn3=0
    nn3only=.false.
! (submode B has a network of its own, dub2_nnb: nn-kit/dubnnb.py; so has the 50 Hz frame,
! dub2_nn16: nn-kit/dubnn16.py)
    if(nvar.ge.4 .and. nvar.le.6) then
       call get_environment_variable('DUB2_NN3',envd,status=i)
       nn3=1
       if(i.eq.0 .and. envd(1:1).eq.'0') nn3=0
       nn3only=i.eq.0 .and. envd(1:1).eq.'2'     !DUB2_NN3=2: the network alone (a test of it)
    endif
    nsps=dub2_nsps(ntrperiod,nvar)
    nfft=PAD*nsps
    hop=nsps/NSTEP
    npts=ntrperiod*12000
    nfr=(npts-nsps)/hop + 1
    nfr0=nfr
    df=12000.0/nfft
    ts=nsps/12000.0
    stride=PAD*mode_dub/nvar               !Bins between adjacent tones
    if(nvar.eq.3 .or. nvar.ge.5) stride=PAD
    if(nvar.eq.4) stride=PAD*mode_dub/2
    if(nvar.eq.5) stride=PAD*dub2_kmult(ntrperiod,mode_dub)
    ckm=1
    czs=COH_NZ
    crat=1.0
    cnt=4
    cohxb=0.0
    if(nvar.eq.5 .and. dub2_kmult(ntrperiod,mode_dub).gt.1) then
       ckm=dub2_kmult(ntrperiod,mode_dub)
       cnt=4*ckm
       cohxb=log(real(ckm))/LN2
       czs=COH_NZ+2*(COH_NZ/8)*ckm
       crat=real((nsps/(COH_NZ*ckm))*COH_NZ*ckm)/nsps
    endif
    ia=max(1,nint(nfa/df))
    ib=min(nfft/2-1,nint(nfb/df))
    if(deep_k.gt.1) then                   !Nested call: the stored window
       ia=deep_ia
       ib=deep_ib
    endif
    nb=ib-ia+1
    nb0=nb - stride*(nq-1)                 !Number of possible positions of tone 0
    tnom=1.0
    if(ntrperiod.le.30) tnom=0.5           !Nominal start of transmission, s
    j0max=min(nfr-1-NSTEP*(nsym-1), nint((tnom+4.5)*12000.0/hop))
    if(nb0.lt.1 .or. j0max.lt.0) return
    ncand=10                               !Candidates tried: quick decode on all, deep on the first ndeep
    ndeep=0
    if(ndepth.eq.2) ndeep=4
    if(ndepth.ge.3) then
       ncand=20
       ndeep=14
    endif
! The blurred pass looks at the QSO frequency only, on spectra where neighbouring tones share
! their cells: the same candidates (fewer lose decodes), but no twenty-fold work for "a crowd" (try) - the second
! strongest cell of a symbol is then always strong.  Measured on sim/blurx.sh: the same decodes,
! an empty 30B period 11.5 -> 2.1 s with all three passes (and see BLURZ2, BLURZ4).
    call get_environment_variable('DUB2_NCAND',envd,status=i)    !(calibration)
    if(i.eq.0) read(envd,*) ncand,ndeep
    if(blur_on) then
       call get_environment_variable('DUB2_BLURC',envd,status=i)
       if(i.eq.0) read(envd,*) ncand,ndeep
    endif
! Drift hypotheses: -ndr..ndr steps of DSTEP quarter-bins over the frame.  80 steps are
! 1.8 bins per symbol (nvar=1): beyond that a tone smears over several bins anyway.
! The other station's transmitter may drift, and nobody sets Max Drift for it in advance: NDRAUTO
! steps either way are always searched - four tone spacings over the frame, 12 Hz/min at 30 s.
    ndrfull=min(80,max(NDRAUTO,nint(max_drift/(DSTEP*df))))
! Three times as far - twelve tone spacings over the frame, 35 Hz/min at 30 s - is searched as
! well, but only for frames that start in the normal time range: a transmitter that drifts
! that much AND a clock that is seconds off are not looked for together (it would triple the
! time of the whole search).  Like the wrong-clock range it has a map of its own and gives
! NEXT candidates on top of the usual ones: merged into one map it halved the decodes in a
! crowd (the best of three times as many drifts is more often a wrong one).
    ndr=max(ndrfull,NDRWIDE)
! DUB-HF: an HF transmitter does not drift by tens of hertz a minute, and the search over the
! drifts is most of the time of a period (0.42 s of 0.67 over 2.7 kHz).  Two tone spacings
! over the frame either way - 30 Hz/min - and no wide range.
    if(nvar.eq.6) then
       ndrfull=min(80,max(NDRAUTO/2,nint(max_drift/(DSTEP*df))))
       ndr=ndrfull
! (dub33: the wide range after all, where it costs nothing - in the QSO window, see lwx - and in
! the second stage when a period leaves time for one)
       ndr=max(ndrfull,NDRWIDE)
    endif
! Submode A: its tones stand 0.6 Hz apart at 60 s, and twelve spacings over the frame are 9 Hz/min
! there.  The whole range (80 steps): 60A drift 10/20/30 Hz/min 2/0/0 -> 28/28/28 of 30, 30A 60 Hz/min
! 0 -> 30; thresholds and noise (100 periods) unchanged, +0.4 s at 60 s.  120 s and longer: no gain
! (more than a tone per symbol).
    if(nvar.eq.5) ndr=max(ndrfull,80)
    call get_environment_variable('DUB2_NDRW',envd,status=i)      !(calibration)
    if(i.eq.0) then
       read(envd,*) i
       ndr=max(ndrfull,i)
    endif
    call get_environment_variable('DUB2_NOWIDE',envd,status=i)
    if(i.eq.0) ndr=ndrfull
! With deep_k periods accumulated the threshold is lower by 1.5 dB per doubling: the models
! assume that much less signal in each period (and cell() counts every period).
    gs=1.0/sqrt(real(deep_k))
    do im=1,NMODEL
       cw0(im)=gs*gmod(im)*(1.0-2.0*pside(im))/(1.0+gs*gmod(im)*(1.0-2.0*pside(im)))
       cw1(im)=gs*gmod(im)*pside(im)/(1.0+gs*gmod(im)*pside(im))
    enddo
    noap=0

    k=0
    do i=1,nsym
       if(any(ipilot(:,nvar).eq.i)) cycle
       k=k+1
       idata(k)=i
    enddo

! Spectrogram of the search range
    nth=1
!$  nth=omp_get_max_threads()
    if(allocated(xfft)) then
       if(size(xfft,1).lt.nfft+2 .or. size(xfft,2).lt.nth) deallocate(xfft)
    endif
    if(.not.allocated(xfft)) allocate(xfft(nfft+2,nth))
    learly=dub2_navail.gt.0 .and. dub2_navail.lt.npts .and. nvar.eq.5 .and. deep_k.eq.1
    nfrfull=nfr
    if(learly) nfr=max(NSTEP,min(nfr,(dub2_navail-nsps)/hop+1))   !(the spectra of what has been received)
    allocate(s(0:nb-1,0:nfr-1))
    if(deep_k.gt.1) then
       s=deep_s
       go to 30
    endif
!$omp parallel do private(i,it)
    do j=0,nfr-1
       it=1
!$     it=omp_get_thread_num()+1
       xfft(1:nsps,it)=iwave(j*hop+1:j*hop+nsps)
       xfft(nsps+1:nfft+2,it)=0.
       call four2a(xfft(1,it),nfft,1,-1,0)
       do i=0,nb-1
          s(i,j)=xfft(2*(ia+i)+1,it)**2 + xfft(2*(ia+i)+2,it)**2
       enddo
    enddo

! Noise level per bin: time average smoothed over frequency.  A bin that stays
! above it all the time (carrier, birdie) is flattened; the clipped average
! ignores the few time steps a hopping signal spends in the bin.
    allocate(base(0:nb-1),sm(0:nb-1))
!$omp parallel do private(k,gam)
    do i=0,nb-1
       if(nvar.eq.6) then                  !DUB-HF: see below
          base(i)=quart(s(i,:),nfr)/0.2877
          cycle
       endif
       base(i)=sum(s(i,:))/nfr
! (six rounds: with several strong stations the plain average starts tens of times too high,
! and each round brings it only part of the way down)
       do k=1,6                !Trimmed mean: leaves out the time steps a strong signal spends in the bin
          gam=sum(s(i,:),mask=s(i,:).lt.3.0*base(i))/max(1,count(s(i,:).lt.3.0*base(i)))
          base(i)=gam/0.8428   !Mean of an exponential variable below 3 times its mean
       enddo
    enddo
! (The mean on purpose.  A median over the same bins keeps a strong signal from lifting the
! floor under itself, but it is the noisier estimate: +/-5% per bin against +/-2%, and at
! the decoding threshold that cost 3-4% of the decodes.)
! DUB-HF shares its frequencies with FT8.  An FT8 signal is in each of its bins a quarter of
! the time, not a sixteenth: the trimmed mean above is lifted by it, the mean over +-50 Hz
! carries that to the bins of the DUB-HF station next to it, and a station of -14 dB among
! FT8 signals was not decoded (10 of 20 in sim/hfmix.sh, all those of -14 dB and weaker).
! So for DUB-HF the level of a bin is the lower quartile of its time steps, which a signal
! there a quarter of the time leaves alone, and the level around a bin is the mean of the
! lower half of those within +-50 Hz, which ignores the bins that are occupied all the same.
! (QLOW: that half of estimates scattered by 10% lies 4% below their mean.)
    do i=0,nb-1
       i1=max(0,i-64)
       i2=min(nb-1,i+64)
       if(nvar.eq.6) then
          sm(i)=lowhalf(base(i1:i2),i2-i1+1)/QLOW
       else
          sm(i)=sum(base(i1:i2))/(i2-i1+1)
! A carrier lifts that mean by its own level: at -5 dB it is 30 dB above the noise of its bin, the
! mean over +-64 bins came out 5-20 times the noise, and every bin within 16 tones of the carrier
! was pressed down to nothing - DUB-30A with a carrier inside its 80 Hz decoded 0 of 4 (dub28;
! the regression test had kept its carrier at 1300 Hz, outside the 80 Hz frame of dub13).  Three
! passes leave out the bins well above the mean; noise alone, a few % from bin to bin, is unchanged.
          if(.not.oldfloor) then
             do kfl=1,3
                nfl=count(base(i1:i2).lt.1.5*sm(i))
                if(nfl.gt.0) sm(i)=sum(base(i1:i2),mask=base(i1:i2).lt.1.5*sm(i))/nfl
             enddo
          endif
       endif
       if(sm(i).le.0.0) sm(i)=1.0
    enddo
    if(ldebug2 .and. nvar.eq.6) write(0,'(a,f7.4)') 'dub2 hf noise: mean clipped level',  &
         sum(min(s,4.0*spread(sm,2,nfr)))/(0.982*sum(sm)*nfr)
!$omp parallel do private(gam)
    do i=0,nb-1
       s(i,:)=s(i,:)/sm(i)
       gam=sum(min(s(i,:),4.0))/(0.982*nfr)        !1.0 for noise alone
! The spectra overlap by 7/8, so gam is the mean of only about 40 independent values
! (sigma 0.15), and a tone of ours adds 0.2 to it: 1.6 leaves both alone.
       if(gam.gt.1.6) s(i,:)=s(i,:)*sm(i)/base(i)  !Persistent: bring its own average to 1
    enddo
    if(nvar.eq.6) then                     !(for the report of a strong station: take_out)
       if(allocated(nlev)) deallocate(nlev)
       allocate(nlev(0:nb-1))
       nlev=sm
    endif
    deallocate(base,sm)

! Carriers.  An FSK tone lasts one symbol, so of the spectra taken a symbol apart it can
! be strong in two at most.  A cell on a straight line of strong cells through four such
! spectra belongs to something else - a carrier, drifting or not, or a burst of wideband
! noise - which would otherwise pass for the likeliest tone of every symbol it crosses.
! In a crowded band - on average more than half a tone of somebody in every signal width -
! tones of different stations line up by chance on some slope, and "carriers" would take
! real tones away (19 of 50 half-overlapped stations decoded, 31 without this test).  Only
! steady carriers are looked for then.
    ncwmax=NCW
    x=0.5
    if(nvar.eq.5 .and. mode_dub.eq.2) then
       x=CROWDB
       call get_environment_variable('DUB2_CROWDB',envd,status=i)   !(calibration)
       if(i.eq.0) read(envd,*,iostat=i) x
    endif
    if(real(count(s.ge.CARTHR))/(real(nb)*nfr)*nq*stride/PAD.gt.x) ncwmax=2
! (DUB-HF has 16 tones: the tones of one station line up on a slope every few symbols, and the
! cells taken for a drifting carrier were its own - a station of 0 dB was reported as -4 dB)
    if(nvar.eq.6) ncwmax=2
    allocate(lcar(0:nb-1,0:nfr-1))
!$omp parallel do private(i)
    do j=0,nfr-1
       do i=0,nb-1
          lcar(i,j)=.false.
          if(s(i,j).ge.CARTHR) lcar(i,j)=on_carrier(i,j)
       enddo
    enddo
    call get_environment_variable('DUB2_NOCAR',envd,status=i)    !(debugging: no carrier blanking)
    if(i.eq.0) lcar=.false.
    if(ldebug2) write(0,'(a,i8,a,i8)') 'dub2 carrier cells',count(lcar),' of strong',count(s.ge.CARTHR)
!$omp parallel do
    do j=0,nfr-1
       where(lcar(:,j)) s(:,j)=1.0
    enddo
    deallocate(lcar)
    if(ldebug2) then
       call system_clock(tick)
       write(0,'(a,f7.3)') 'dub2 time spectra+noise+carriers',real(tick-tick0)/real(trate)
    endif
! Early decode: the time steps not received yet are given the noise level, as those outside the
! recording are: erasures.  (After the noise and the carriers, which they would bias.)
    if(nfr.lt.nfrfull) then
       allocate(spad(0:nb-1,0:nfrfull-1))
       spad=1.0
       spad(:,0:nfr-1)=s
       call move_alloc(spad,s)
       nfr=nfrfull
    endif
    if(lavg .and. lnew .and. .not.learly) call deep_put     !(the accumulation stores whole periods)
    if(deep_k.eq.1) call blur_put

30  continue
    if(nresume.gt.0) go to 45              !The late pass: no search, see dub2_more
! A wrong clock at either end of the path.  The frame is looked for from 3 s before the nominal
! start to 7 s after it; up to four of its symbols may then lie outside the recording.  Those
! time steps are given the noise level: every tone of such a symbol is equally likely, so it
! counts as an erasure, and the 16 check symbols of the code cover the loss if the rest of
! the frame is strong enough.
! (DUB-HF: seven of its 40 short symbols - 2.2 s; its code corrects four of 18 symbol pairs)
    npad=merge(7,4,nvar.eq.6)*NSTEP
    npre=min(npad,nint(3.0*12000.0/hop))
    npost=min(npad,max(0,nint((tnom+7.0)*12000.0/hop) + NSTEP*(nsym-1) - (nfr-1)))
    call get_environment_variable('DUB2_NOPAD',envd,status=i)
    if(i.eq.0) then
       npre=0
       npost=0
    endif
    if(npre+npost.gt.0) then
       allocate(spad(0:nb-1,0:nfr+npre+npost-1))
       spad=1.0
       spad(:,npre:npre+nfr-1)=s
       call move_alloc(spad,s)
       nfr=nfr+npre+npost
       tnom=tnom + npre*hop/12000.0
    endif
! (the range searched before the padding, in the new time steps: its candidates are chosen as
! they always were, and those of the wide range come on top of them - in a crowd the wide
! range otherwise took half of the places: 12 of 60 decoded where it had been 24)
! The frame network was trained with other stations on top of the wanted one, so it is given
! the spectra as they were received: erasing a decoded frame (erase) takes with it every cell
! a weaker station shares with that frame.
    if(nn3.eq.1) allocate(s0,source=s)
    jn1=npre
! Submode B: the normal range from 1 s before the recording.  A frame that starts there was a
! candidate of the wrong-clock range, which gets only the quick search in the first round and the
! second stage after it: 1 s early, 27 of 30 at -24.7 dB at 30 s; so, 30 (noise, threshold, time unchanged).
    if(nvar.eq.5 .and. mode_dub.eq.2) then
       x=1.0
       call get_environment_variable('DUB2_JN1S',envd,status=i)
       if(i.eq.0) read(envd,*,iostat=i) x
       jn1=max(0,npre-nint(x*12000.0/hop))
    endif
    jn2=npre+j0max
    j0max=min(nfr-1-NSTEP*(nsym-1), nint((tnom+merge(4.5,7.0,i.eq.0))*12000.0/hop))
    jn2=min(jn2,j0max)
    allocate(crow(0:nb-1),cp(0:nb-1,0:j0max,npil),logw(0:nb0-1,0:nfr-1),cs(0:nb/stride+1),met(0:nb0-1,0:j0max))
    allocate(idr(0:nb0-1,0:j0max),xbest(0:j0max),ibest(0:j0max),bbest(0:j0max),dbest(0:j0max))
    if(nvar.eq.5 .and. nlist.ge.1) then
       allocate(xcl(0:nb0-1,0:j0max),icl(0:nb0-1,0:j0max),dcl(0:nb0-1,0:j0max))
       xcl=-1.e30
    endif
    allocate(metd(0:nb0-1,0:j0max),metr(0:nb0-1,0:j0max,2),idrr(0:nb0-1,0:j0max,2),lwin(0:nb0-1))
    nfresh=0
    allocate(ltone(DUB2_NSYMMAX,max(nlist,1)))
    do i=1,nlist
       call dub2_gen(lc77(i),0,nvar,ltone(:,i))
    enddo
    b1=max(0,nint((nfqso-ntol)/df)-ia)       !Window around the QSO frequency
    b2=min(nb0-1,nint((nfqso+ntol)/df)-ia)
    if(lavg .and. b2.ge.b1) allocate(llnow(0:DUB2_Q-1,DUB2_NMAX,2,NAC),metw(b1:b2,0:j0max))
    wbest=-1.e30
    il=0
    nw=0
    taud=log(27.0*max(nlist,1)) + 13.0*LN2   !Data-only test: nlist messages x the few cells around a signal, 13 bits margin
! Search and decode; then flatten the frames just decoded and search again: a strong
! signal otherwise fills the candidate list and hides weaker ones (up to NROUND rounds).
    nrounds=12
    if(ndepth.ge.3) nrounds=NROUND
    call get_environment_variable('DUB2_DEBUG',envd,status=i)
    ldebug2=i.eq.0
    nerased=0
    shadowed=.true.
    nboost=0
    shlast=-1.
    nnsdone=.false.
    lext=.false.
    lextnew=.false.
    tsync1=0.1
! Each round and each shadow search costs time, and a crowded band could take longer than
! the gap before the next period.  Past 15% of the period nothing new is started: what has
! been decoded by then is reported.
    call system_clock(tick0,trate)
    tgeq=0.
    tcal=-1.
! The one-second limit is the operator's requirement for 15 and 30 s; longer periods get more in
! proportion to the square root of the period (60 s 1.3 s, 120 s 1.9 s, 300 s 3.0 s): at 120 and
! 300 s the spectra and the first search alone took more than a second, and the decoder stopped
! after one quick pass (dub28).
    tlim=min(0.15*ntrperiod,TLIMIT*max(1.0,sqrt(ntrperiod/30.0)))
! In the program (and jt9, dubdec) the whole decode has a budget: up to the next transmission
! (lib/dub/dub_time.f90).  The normal search takes 0.65 of what is left of it, the second stage
! and the passes after it the rest.  (QMAP calls the decoder without one: the rule above.)
    tbud=dub_left()
! (the early decode: the main search a part of its time, the blurred and the drift pass the rest -
! the main search alone took all of it, and those passes never ran)
    if(learly .and. .not.sub_on .and. tbud.lt.1.e20) then
       x=EARLYMAIN
       call get_environment_variable('DUB2_EARLYMAIN',envd,status=i)   !(calibration)
       if(i.eq.0) read(envd,*,iostat=i) x
       tbud=x*tbud
    endif
    if(tbud.lt.1.e20) then
       tbud=max(0.3,tbud)
       tlim=0.65*tbud
    else
       tbud=0.1*ntrperiod
    endif
    call get_environment_variable('DUB2_TLIMIT',envd,status=i)   !(tests on a busy computer)
    if(i.eq.0) read(envd,*,iostat=i) tlim
    tres=0.
! The second stage (below) needs time the 15 s periods never have: their budget, 0.9 s, is gone
! when the first round ends, so a station with a clock 1.5 s off or a drift of 60 Hz/min was
! never decoded there (0-3 of 30).  The QSO window is a twentieth of the band: there the first
! round searches the second stage's ranges too (dub32), in a few hundredths of a second, and
! their best alignments join its candidates.  Searched in the whole band, they still come later.
    xw1=max(0,b1-ndr*DSTEP)                  !(the drift moves the tones of a frame this far)
    xw2=min(nb0-1,b2+ndr*DSTEP)
    do iround=1,nrounds
    nbefore=ndec
    lwx=iround.eq.1 .and. deep_k.eq.1 .and. .not.sub_on .and. .not.nowx .and. b2.ge.b1 .and.  &
         (npre+npost.gt.0 .or. ndr.gt.ndrfull)
! Where the maps have to be computed: everywhere in the first round; afterwards only the
! positions of tone 0 whose frame touches a cell erased since (frames nfresh+1..nerased), with
! the drift of either frame and the width of the erasure as margin.
    if(iround.eq.1 .or. lextnew) then
       nwin=1
       wlo(1)=0
       whi(1)=nb0-1
    else
       lwin=.false.
       do n=nfresh+1,nerased
          k=2*ndr*DSTEP + ehw(n) + 2*PAD
          lwin(max(0,eb(n)-stride*(nq-1)-k):min(nb0-1,eb(n)+stride*(nq-1)+k))=.true.
       enddo
       nwin=0
       do b=0,nb0-1
          if(.not.lwin(b)) cycle
          if(b.eq.0) then
             nwin=nwin+1
             wlo(nwin)=b
          else if(.not.lwin(b-1)) then
             nwin=nwin+1
             wlo(nwin)=b
          endif
          whi(nwin)=b
       enddo
    endif
    nfresh=nerased
    do isync=1,2
       im=msync(isync)
! log of the likelihood averaged over the 1024 tones, for every position of tone 0.
! The likelihoods themselves are kept only for the spectra a pilot can lie in.
!$omp parallel do private(r,n,i,k,b,cs,crow,j0,iw,i1w,i2w,i3w)
       do j=0,nfr-1
! A frame starts at step 0..j0max and its symbols follow NSTEP steps apart: with the long
! symbols of the 300 s period that leaves steps no symbol can start at.  Their part of
! logw is never read, and never written either (so it takes no memory).
          if(mod(j,NSTEP).gt.j0max) cycle
          if(.not.(lext .or. lwx) .and. (j.lt.jn1 .or. j.gt.jn2+NSTEP*(nsym-1))) cycle    !(first stage: the normal range)
! (second stage: outside the normal range frames are looked for at every second step only)
          if((lext .or. lwx) .and. (j.lt.jn1 .or. j.gt.jn2+NSTEP*(nsym-1)) .and. mod(j,2).ne.0) cycle
          do iw=1,nwin
             i1w=wlo(iw)
             i3w=whi(iw)
             if(.not.lext .and. (j.lt.jn1 .or. j.gt.jn2+NSTEP*(nsym-1))) then   !(round 1: the QSO window only)
                i1w=max(i1w,xw1)
                i3w=min(i3w,xw2)
             endif
             i2w=min(nb-1,i3w+stride*(nq-1))
             do i=i1w,i2w
                crow(i)=cell(im,i,j)
             enddo
             do k=1,npil
                j0=j-NSTEP*(ipilot(k,nvar)-1)
                if(j0.ge.0 .and. j0.le.j0max) cp(i1w:i2w,j0,k)=crow(i1w:i2w)
             enddo
             do r=0,stride-1
                n=0
                cs(0)=0.d0
                do i=i1w+r,i2w,stride
                   n=n+1
                   cs(n)=cs(n-1) + exp(min(crow(i),25.0))
                enddo
                k=0
                do b=i1w+r,i3w,stride
                   logw(b,j)=log(max(real(cs(k+nq)-cs(k)),1.e-3)/nq)
                   k=k+1
                enddo
             enddo
          enddo
       enddo
! Likelihood that a frame starts at time step j with tone 0 at bin b, best over the drifts
       if(.not.allocated(metxr) .and. ndr.gt.ndrfull) then
          allocate(metxr(0:nb0-1,0:j0max,2),idxr(0:nb0-1,0:j0max,2))
          metxr=-1.e30
          idxr=0
       endif
! (the first round of the second stage keeps the maps of the normal range: nothing has changed there)
       do iw=1,nwin
          if(lextnew) then
             metr(wlo(iw):whi(iw),0:jn1-1,isync)=-1.e30
             metr(wlo(iw):whi(iw),jn2+1:j0max,isync)=-1.e30
          else
             metr(wlo(iw):whi(iw),:,isync)=-1.e30
             idrr(wlo(iw):whi(iw),:,isync)=0
          endif
          if(ndr.gt.ndrfull) metxr(wlo(iw):whi(iw),:,isync)=-1.e30
       enddo
       lgok=.false.
       lgchk=.false.
       if(dub_gpu_on().ne.0) call gpu_sync(isync,lgok,lgchk)
       if(.not.lgok) call sync_passes(isync)
       if(lgchk) call gpu_compare(isync)
       met=metr(:,:,isync)
       idr=idrr(:,:,isync)
       call deplateau(met)
       where(metr(:,:,isync).lt.-1.e29) met=-1.e30     !(rows not searched)
! Debugging aid: DUB2_SPY holds "f dt" of a known signal; print what the sync map has there and how many alignments have more
       if(ldebug2 .and. iround.eq.1) then
          call get_environment_variable('DUB2_SPY',envd,status=i)
          if(i.eq.0) then
             read(envd,*,iostat=i) spyf,spyt
             b=max(1,min(nb0-2,nint(spyf/df)-ia))
             j=max(1,min(j0max-1,nint((spyt+tnom)*12000.0/hop)))
             spym=maxval(met(b-1:b+1,j-1:j+1))
             write(0,'(a,i2,a,f8.2,a,i8,a,i8,a,f8.2)') 'dub2 spy sync',isync,' metric',spym,' better in window',  &
                  count(met(max(0,b1):min(nb0-1,b2),jn1:jn2).gt.spym),' in band',count(met(:,jn1:jn2).gt.spym),' max',maxval(met(:,jn1:jn2))
          endif
       endif
! Expected messages: every one, as a whole, at every time and frequency of the window.
! Two conditions: the whole frame (pilots + data) must stand out of noise, and the
! data symbols alone must single out this message - pilots are the same in every
! DUB2 frame, so without the second test any strong signal "matched".
       xbest=-1.e30
! (206 messages x 36 symbols at every alignment of the window: the likelihood of a cell - a
! square root and the logarithm of a Bessel function in the steady model - was worked out
! 100 million times a period, 0.3 s of DUB-HF's 0.7.  Each cell once, into a table: the same
! numbers.)
! Each alignment is tried straight and, when the sync map found a drift there, along that drift
! too (dub28: before, the list assumed a steady frequency).  One more hypothesis at most: 1 bit.
       call get_environment_variable('DUB2_NOLISTDRIFT',envd,status=i)
       nolistdrift=i.eq.0
       taud=log(27.0*max(nlist,1)) + 13.0*LN2
       if(.not.nolistdrift) taud=taud+LN2
       iomax=0
       if(.not.nolistdrift) iomax=ndrfull*DSTEP
       if(nlist.ge.1 .and. iround.eq.1 .and. b2.ge.b1) then
          if(allocated(ctab)) deallocate(ctab)
          allocate(ctab(max(0,b1-iomax):min(nb-1,b2+stride*(nq-1)+iomax),0:nfr-1))
!$omp parallel do private(i)
          do j=0,nfr-1
             do i=lbound(ctab,1),ubound(ctab,1)
                ctab(i,j)=min(cell(im,i,j),25.0)
             enddo
          enddo
       endif
! (the drift only at the 40 best alignments of the window: everywhere it cost 0.9 s a period)
       metlim=1.e30
       if(.not.nolistdrift .and. nlist.ge.1 .and. iround.eq.1 .and. b2.ge.b1) metlim=topk(40)
!$omp parallel do private(b,w,k,xp,jp,i,x,ihl,idl,iol) if(nlist.ge.1)
       do j=jn1,jn2
          if(nlist.lt.1 .or. iround.gt.1) cycle
          do b=b1,b2
           do ihl=0,1
             idl=0
             if(ihl.eq.1) then
                if(nolistdrift .or. j.gt.j0max) exit
                if(met(b,j).lt.metlim) exit
                idl=idr(b,j)
                if(idl.eq.0) exit
             endif
             w=0.
             do k=1,ndat
                iol=max(0,min(nb0-1,b+ioffs(idata(k),idl)))
                w=w + logw(iol,j+NSTEP*(idata(k)-1))
             enddo
             xp=0.
             do k=1,npil
                jp=j+NSTEP*(ipilot(k,nvar)-1)
                iol=b+ioffs(ipilot(k,nvar),idl)
                xp=xp + min(cp(max(0,min(nb-1,iol+stride*ptone(k,nvar))),j,k),25.0)  &
                     - logw(max(0,min(nb0-1,iol)),jp)
             enddo
             do i=1,nlist
                x=-w
                do k=1,ndat
! clipped like the sum inside logw, so a symbol never counts for more than log(1024)
                   iol=b+ioffs(idata(k),idl)+stride*ltone(idata(k),i)
                   x=x + ctab(max(lbound(ctab,1),min(ubound(ctab,1),iol)),j+NSTEP*(idata(k)-1))
                enddo
                if(allocated(xcl) .and. j.le.j0max) then
                   if(x+xp.gt.xcl(b,j)) then
                      xcl(b,j)=x+xp
                      icl(b,j)=i
                      dcl(b,j)=idl
                   endif
                endif
                if(x+xp.gt.xbest(j) .and. x.gt.taud) then
                   xbest(j)=x+xp
                   ibest(j)=i
                   bbest(j)=b
                   dbest(j)=idl
                endif
             enddo
           enddo
          enddo
       enddo
       do j=0,j0max
          if(xbest(j).gt.wbest) then
             wbest=xbest(j)
             il=ibest(j)
             jl=j
             bl=bbest(j)
             dl=dbest(j)
          endif
       enddo
! For averaging: the best alignments inside the window and their likelihoods
       if(allocated(llnow) .and. iround.eq.1) then
          metw=met(b1:b2,:)
          metw(:,0:jn1-1)=-1.e30             !(the normal range only, as before dub32: see lwx)
          metw(:,jn2+1:j0max)=-1.e30
          do ic=1,NAC
             jb=maxloc(metw)
             b=jb(1)+b1-1
             j=jb(2)-1
             if(metw(b,j).lt.-1.e29) exit
             nw(isync)=ic
             wb(ic,isync)=b
             wj(ic,isync)=j
             wd(ic,isync)=idr(b,j)
             call fill_ll(im,b,j,idr(b,j),llnow(:,:,isync,ic))
             metw(max(b1,b-3):min(b2,b+3),max(0,j-4):min(j0max,j+4))=-1.e30
          enddo
       endif
! Where the operator expects the other station - nfqso +/- ntol - the three best alignments
! of each sync model are always tried, and first (the deep pass takes the head of the list):
! over a whole passband noise can make higher peaks than a weak signal there.  Worth 1 decode
! in 60 at the threshold.  Trying nearly every alignment of the window (NWINC=80) gave 2 in
! 60 and thirty times the trials, i.e. as many more chances of a false decode: not done.
! Submode A with an a-priori callsign: the frame has three pilots, and the search loses it among
! the peaks of noise before the decoder would fail (-27.5 dB: not among the candidates in 9
! files of 30).  The callsign fills COH_NAK data symbols: with their tones the frame has seven
! known symbols, and every second candidate of the window is the best by those seven.
       lapw=nvar.eq.5 .and. nap.ge.1 .and. .not.nocoha .and. b2.ge.b1 .and. .not.nowin .and. .not.lextnew
       if(lapw) then
          if(allocated(meta)) deallocate(meta)
          allocate(meta(b1:b2,jn1:jn2))
          do k=1,COH_NAK
             n=0
             do i=1,mb
                n=2*n + merge(1,0,apc77(1)(mb*(k-1)+i:mb*(k-1)+i).eq.'1')
             enddo
             tap(k)=tmap(n,APK(k),nf)
          enddo
!$omp parallel do private(b,k,x)
          do j=jn1,jn2
             do b=b1,b2
                x=met(b,j)
                do k=1,COH_NAK
                   x=x + min(cell(im,max(0,min(nb-1,b+stride*tap(k))),j+NSTEP*(idata(APK(k))-1)),25.0)  &
                        - logw(b,j+NSTEP*(idata(APK(k))-1))
                enddo
                meta(b,j)=x
             enddo
          enddo
       endif
       nkw(isync)=0
       do ic=1,nwc
          if(b2.lt.b1 .or. nowin .or. lextnew) exit
          jb=maxloc(met(b1:b2,jn1:jn2))
          if(lapw .and. mod(ic,2).eq.0) jb=maxloc(meta)
          b=jb(1)+b1-1
          j=jb(2)-1+jn1
          if(lapw) meta(max(b1,b-NNEAR):min(b2,b+NNEAR),max(jn1,j-4):min(jn2,j+4))=-1.e30
          if(met(b,j).lt.-1.e29) cycle
          nkw(isync)=nkw(isync)+1
          kb(nkw(isync),isync)=b
          kj(nkw(isync),isync)=j
          kd(nkw(isync),isync)=idr(b,j)
          met(max(0,b-NNEAR):min(nb0-1,b+NNEAR),max(jn1,j-4):min(jn2,j+4))=-1.e30
       enddo
! Strongest peaks, one per neighbourhood
       nl(isync)=0
       do ic=1,ncand/2
          if(lextnew) exit                   !(the normal range has just been through its last round)
          jb=maxloc(met(:,jn1:jn2))
          b=jb(1)-1
          j=jb(2)-1+jn1
          if(met(b,j).lt.-1.e29) exit
          nl(isync)=nl(isync)+1
          lb(nl(isync),isync)=b
          lj(nl(isync),isync)=j
          ld(nl(isync),isync)=idr(b,j)
! (a strong frame has side peaks 1.5 and 2.5 bins either side of its own: one neighbourhood)
          met(max(0,b-NNEAR):min(nb0-1,b+NNEAR),max(jn1,j-4):min(jn2,j+4))=-1.e30
       enddo
! DUB-HF among FT8 signals.  The four pilots of a frame are found by chance in the energy of
! an FT8 signal at thousands of alignments, each as good a peak as a real frame of -14 dB (the
! likelihood of a strong cell is capped): the strongest peaks were all theirs, and no DUB-HF
! station of -14 dB or less was decoded between FT8 signals (sim/hfmix.sh).  So besides the
! strongest peaks the best alignment of every stripe of four tones is tried: an FT8 signal
! can fill the few stripes it lies in, not the list.  A quick look with the steady model and
! the network only (see the decode passes).
       nst(isync)=0
       call get_environment_variable('DUB2_NOSTRIPE',envd,status=i)   !(a test)
       nostripe=i.eq.0
       do ic=1,NSTR
          if(nvar.ne.6 .or. deep_k.gt.1 .or. lextnew .or. blur_on) exit
          if(nostripe) exit
          jb=maxloc(met(:,jn1:jn2))
          b=jb(1)-1
          j=jb(2)-1+jn1
          if(met(b,j).lt.-1.e29) exit
          nst(isync)=ic
          stb(ic,isync)=b
          stj(ic,isync)=j
          std(ic,isync)=idr(b,j)
          i=(b/(4*PAD))*4*PAD
          met(i:min(nb0-1,i+4*PAD-1),jn1:jn2)=-1.e30
       enddo
! A station whose clock is wrong (or ours): the best alignments outside the normal range
       nxt(isync)=0
       met(:,jn1:jn2)=-1.e30
       do ic=1,NEXT
          if(.not.(lext .or. lwx) .or. (jn1.eq.0 .and. jn2.eq.j0max)) exit
          jb=maxloc(met)
          b=jb(1)-1
          j=jb(2)-1
          if(met(b,j).lt.-1.e29) exit
          nxt(isync)=ic
          xtb(ic,isync)=b
          xtj(ic,isync)=j
          xtd(ic,isync)=idr(b,j)
          met(max(0,b-NNEAR):min(nb0-1,b+NNEAR),max(0,j-4):min(j0max,j+4))=-1.e30
       enddo
! A transmitter that drifts a lot: the best alignments of the wide drift range
       if(ndr.gt.ndrfull .and. (lext .or. lwx)) then
          met=metxr(:,:,isync)
          call deplateau(met)
          where(metxr(:,:,isync).lt.-1.e29) met=-1.e30
          do ic=1,NEXT
             jb=maxloc(met)
             b=jb(1)-1
             j=jb(2)-1
             if(met(b,j).lt.-1.e29) exit
             nxt(isync)=nxt(isync)+1
             xtb(nxt(isync),isync)=b
             xtj(nxt(isync),isync)=j
             xtd(nxt(isync),isync)=idxr(b,j,isync)
             met(max(0,b-NNEAR):min(nb0-1,b+NNEAR),max(0,j-4):min(j0max,j+4))=-1.e30
          enddo
       endif
    enddo
    if(ldebug2) then
       call system_clock(tick)
       write(0,'(a,f7.3)') 'dub2 time sync maps',real(tick-tick0)/real(trate)
    endif
! The time budget.  The first search is always followed by a quick pass over its candidates
! (0.4 s at least are left for it: long periods and a wide drift search take longer than
! TLIMIT to get here); everything after that stops at the limit, running decodes included.
! A weak signal keeps the deep pass busy up to the limit, so the second stage (below) never got
! its turn: 0.7 of the time of the first maps is held back from the first round for it, and
! given back when the round ends (dub31; 30A, 30 files: 2 s early 0 -> 29, 4 s late 0 -> 26,
! drift 20 Hz/min 0 -> 29, blind, a-priori and spread thresholds unchanged).
    if(iround.eq.1 .and. deep_k.eq.1) then
       call system_clock(tick)
       tsync1=real(tick-tick0)/real(trate) + tgeq     !(with the GPU: the time the CPU would have taken, see gpu_sync)
       tlim=max(tlim,real(tick-tick0)/real(trate)+0.4)
       tres=0.
       if(iround.lt.nrounds .and. .not.sub_on .and. (npre+npost.gt.0 .or. ndr.gt.ndrfull))  &
            tres=max(0.,min(0.7*tsync1,tlim-real(tick-tick0)/real(trate)-0.4))
       if(ldebug2) write(0,'(a,f7.3,a,f7.3,a,f7.3)') 'dub2 budget first maps',tsync1,' of them cpu equivalent',tgeq,  &
            ' held back',tres
       tlim=tlim-tres
       call dub2_set_deadline(tlim-real(tick-tick0)/real(trate))
    endif
    nc=0                                   !Merge the two lists, best of each first
    do ic=1,2*NWINC                        !(three of the QSO window first, the rest after the others)
       if(ic.gt.NWINC) exit
       if(ic.eq.4) exit
       do isync=1,2
          if(ic.gt.nkw(isync)) cycle
          near=.false.
          do i=1,nc
             if(abs(cb(i)-kb(ic,isync)).le.NNEAR .and. abs(cj(i)-kj(ic,isync)).le.4) near=.true.
          enddo
          if(near) cycle
          nc=nc+1
          cb(nc)=kb(ic,isync)
          cj(nc)=kj(ic,isync)
          cd(nc)=kd(ic,isync)
       enddo
    enddo
    nwtop=nc
    do ic=1,ncand/2
       do isync=1,2
          if(ic.gt.nl(isync)) cycle
          near=.false.
          do i=1,nc
             if(abs(cb(i)-lb(ic,isync)).le.NNEAR .and. abs(cj(i)-lj(ic,isync)).le.4) near=.true.
          enddo
          if(near) cycle
          nc=nc+1
          cb(nc)=lb(ic,isync)
          cj(nc)=lj(ic,isync)
          cd(nc)=ld(ic,isync)
       enddo
    enddo
! The rest of the window (nearly all of its alignments): a quick decode each, and in the deep
! pass only the cheap test with the first callsign assumed (CQ, MyCall), which needs 28 bits less.
    iwx=nc+1
    do ic=4,nwc
       do isync=1,2
          if(ic.gt.nkw(isync) .or. nc.ge.MAXCAND) cycle
          near=.false.
          do i=1,nc
             if(abs(cb(i)-kb(ic,isync)).le.NNEAR .and. abs(cj(i)-kj(ic,isync)).le.4) near=.true.
          enddo
          if(near) cycle
          nc=nc+1
          cb(nc)=kb(ic,isync)
          cj(nc)=kj(ic,isync)
          cd(nc)=kd(ic,isync)
       enddo
    enddo
    nmain=nc
    do ic=1,NSTR                           !DUB-HF: the stripes
       do isync=1,2
          if(ic.gt.nst(isync) .or. nc.ge.MAXCAND) cycle
          near=.false.
          do i=1,nc
             if(abs(cb(i)-stb(ic,isync)).le.NNEAR .and. abs(cj(i)-stj(ic,isync)).le.4) near=.true.
          enddo
          if(near) cycle
          nc=nc+1
          cb(nc)=stb(ic,isync)
          cj(nc)=stj(ic,isync)
          cd(nc)=std(ic,isync)
       enddo
    enddo
    nstripe=nc
    do ic=1,4*NEXT                         !The wrong-clock and the wide drift range, last
       do isync=1,2
          if(ic.gt.nxt(isync) .or. nc.ge.MAXCAND) cycle
          near=.false.
          do i=1,nc
! (the normal range has a peak at the place of a fast drifter too, with the largest drift it
! knows: not the same candidate)
! (nor is a frame that starts just outside the normal range the candidate at the edge of it: that
! one is the same frame cut short, 1.5 s late in DUB-HF 1 of 30 decoded - dub33)
             if(i.le.nstripe .and. (xtj(ic,isync).lt.jn1 .or. xtj(ic,isync).gt.jn2)) cycle
! (nor is a drift beyond the normal range the candidate of the normal range with the largest
! drift that range has - DUB-HF, four steps: 60 Hz/min was 17 of 30 for that, dub34)
             if(i.le.nstripe .and. abs(xtd(ic,isync)).gt.ndrfull) cycle
             if(abs(cb(i)-xtb(ic,isync)).le.NNEAR .and. abs(cj(i)-xtj(ic,isync)).le.4 .and.  &
                  abs(cd(i)-xtd(ic,isync)).le.NDRAUTO/2) near=.true.
          enddo
          if(near) cycle
          nc=nc+1
          cb(nc)=xtb(ic,isync)
          cj(nc)=xtj(ic,isync)
          cd(nc)=xtd(ic,isync)
       enddo
    enddo
    if(lextnew) iwx=nc+1                   !(alone in this round: the deep pass is theirs)

! A-priori first callsign (29 bits): the symbols it fills are fixed; the one it ends in is
! fixed except its last bits (1 bit of a 10-bit symbol, 3 bits of an 8-bit one)
    apval=0
    apn=0
    do i=1,(NAPBITS+mb-1)/mb
       apn(i)=2**max(0,mb*i-NAPBITS)
       do ih=1,min(nap,2)
          n=0
          do k=1,mb
             n=2*n
             if(mb*(i-1)+k.le.NAPBITS) n=n + merge(1,0,apc77(ih)(mb*(i-1)+k:mb*(i-1)+k).eq.'1')
          enddo
          do k=1,apn(i)
             apval(k,i,ih)=n+k-1
          enddo
       enddo
    enddo

    if(ldebug2) then
       do ic=1,nc
          write(0,'(a,i2,a,i3,a,f8.2,a,f6.2,a,i4)') 'dub2 round',iround,' cand',ic,' f',(ia+cb(ic))*df,' dt',cj(ic)*hop/12000.0-tnom,' drift',cd(ic)
       enddo
    endif
! Decode: a quick pass over all candidates, then a deep one over the best
    call dub2_gen(repeat('0',77),0,nvar,itone)   !Makes sure the codec tables exist before the threads start
    do ipass=1,2
       ibudget=2000
       if(ipass.eq.2) ibudget=100000
       cdec=-1
! The deep pass is the expensive one.  It is left for the round in which the quick pass finds
! nothing more: strong stations are then decoded and erased first, each in a fraction of a
! second, and the time that remains goes to the weak ones.
       if(ipass.eq.2 .and. ndec.gt.nbefore) exit
! ... and before it, a look for stations hidden behind the frames already erased (shadow)
       if(ipass.eq.2 .and. .not.shadowed) then
          do n=1,nerased
             call system_clock(tick)
             if(real(tick-tick0)/real(trate).gt.tlim) exit
             call shadow(n)
             if(nn3.eq.1 .and. deep_k.eq.1 .and. ndec.eq.nbefore) call nnshadow(n)
          enddo
          shadowed=.true.
          if(ndec.gt.nbefore) exit
       endif
! Every (candidate, model) pair is a task of its own, the first model of every candidate first: the result is
! that of going through the models of a candidate in turn and stopping at the first that
! decodes (the lowest model that decodes is kept, and the models above it are skipped once it
! has), but a candidate no longer waits for one thread - on a processor with slow and fast
! cores, or a busy one, an empty period took as long as its slowest chain of models.
       cmod=huge(1)
       nmod=NMODEL+NNN+nn3
! DUB-HF: one more model, the pairs of symbols detected together (fill_pairs) - in the deep pass
       impair=0
       if(nvar.eq.6 .and. deep_k.eq.1 .and. .not.nopair) then
          nmod=nmod+1
          impair=nmod
       endif
! The pair model takes the candidates of the wrong-clock and wide drift ranges after the first
! nxfirst of the others, not last: the 15 s budget ended the pass before their turn (drift
! 60 Hz/min: the candidate was there in 30 files of 30 and decoded in 24).
! Only the best nxtop of them: a carrier that sweeps through the signal gives a lot of drifters,
! and with all of those first the real candidate got no time (25 files of 30 became 0).
! Submode A: one more model, the symbols detected with their neighbours as a phase reference
! (fill_coh) - in the deep pass, after the others
       imcoh=0
       ncohf=max(0,min(ncohf,MAXCOHN-COH_NRA-ncohn))
! (the mean of several periods: the same model over their audio together - fill_coh_avg; no
! ranks for fading or the callsign, no words under the threshold)
       lcavg=nvar.eq.5 .and. deep_k.gt.1 .and. .not.blur_on .and. .not.noacoh
       if(lcavg) lcavg=allocated(deep(iand(iseq,1))%w)
       if(lcavg) lcavg=size(deep(iand(iseq,1))%w,1).eq.npts .and. size(deep(iand(iseq,1))%w,2).ge.deep_k
       if(lcavg) then
          ncohf=0
          cohsub=0.
          nocoha=.true.
       endif
       if(nvar.eq.5 .and. (deep_k.eq.1 .or. lcavg) .and. .not.noacoh) then
          nmod=nmod+1
          imcoh=nmod
       endif
! (fill_coh: the QSO window first, all of it - the time is up after some 16 candidates, and ten
! of those were peaks of noise elsewhere in the band while the frame waited as the eighth of the
! window.  30 s, -27.5 dB, 30 files: 9 decoded, 12 with no limit of time.)
       k=0
       do ic=1,nc
          if(ic.le.nwtop .or. (ic.ge.iwx .and. ic.le.nmain)) then
             k=k+1
             ipermc(k)=ic
          endif
       enddo
       do ic=1,nc
          if(.not.(ic.le.nwtop .or. (ic.ge.iwx .and. ic.le.nmain))) then
             k=k+1
             ipermc(k)=ic
          endif
       enddo
       k=min(nxfirst,nstripe)
       i=0
       j=0
       do ic=1,nc
          if(j.lt.nc-nstripe .and. i.ge.k .and. (j.lt.nxtop .or. i.ge.nstripe)) then
             j=j+1
             iperm(ic)=nstripe+j
          else
             i=i+1
             iperm(ic)=i
          endif
       enddo
       xlbest=-1.e30
       xltau=log(real(max(1,nlist))*max(1,ndeep))/LN2+12.7+13.0
       tkcf=0
       tkct=0
       ncfc=0
!$omp parallel do private(ic,im,ih,icr,ipa,ii,lapc,tap,tkc0,tkc1,densr,dnr,gtv,c77v,vsc,dens,densf,densg,densc,lcoh,bloc,ok,tick,aponly,i1,xl,k) schedule(dynamic)
       do ip=1,nc*nmod
          im=(ip-1)/nc+1
! (DUB-HF: the pair model is the strongest, so in the deep pass it goes first - the 15 s budget ends the pass early;
! submode A: so is fill_coh, and the searches of the other models that fail took all the time before its turn)
          if(ipass.eq.2 .and. impair+imcoh.gt.0) im=merge(impair+imcoh,im-1,im.eq.1)
          ic=mod(ip-1,nc)+1
          if(im.eq.impair .and. ipass.eq.2) ic=iperm(ic)
          if(im.eq.imcoh .and. ipass.eq.2 .and. .not.nocohw) ic=ipermc(ic)
          aponly=ipass.eq.2 .and. ic.ge.iwx
! (DUB-HF: the candidates of the wrong-clock and wide drift ranges get the pair model in full -
! the other models find them only 3 dB above the threshold of the pair model)
          if(im.eq.impair .and. ic.gt.nstripe) aponly=.false.
! (submode A: fill_coh reads a frame 1 dB below the level at which the search puts it among its
! best three - it takes the other alignments of the QSO window too)
          if(im.eq.imcoh .and. ic.ge.iwx .and. ic.le.nmain) aponly=.false.
          if(ipass.eq.2 .and. ic.gt.merge(min(ndeep,4),ndeep,lextnew) .and. .not.aponly .and.  &
               .not.(im.eq.impair .and. ic.gt.nstripe) .and. .not.(im.eq.imcoh .and. ic.ge.iwx .and. ic.le.nmain)) cycle
          if(aponly .and. (nap.lt.1 .or. (im.ne.1 .and. im.ne.impair .and. .not.(nvar.eq.5 .and. im.eq.2)))) cycle
          if(cj(ic).lt.0) cycle                    !Already decoded
          if(cmod(ic).lt.im) cycle                 !... or just now, by a model before this one
          if(ic.gt.nmain .and. ic.le.nstripe) then !The stripes of DUB-HF: a quick look
             if(ipass.eq.2 .or. (im.ne.1 .and. im.le.NMODEL+NNN)) cycle
          endif
          if(nn3only .and. im.le.NMODEL+NNN) cycle
          if(nvar.ge.6 .and. im.gt.NMODEL .and. im.le.NMODEL+NNN) cycle   !No cell networks for the narrow frames
          call system_clock(tick)                  !Out of time: nothing new is started
          if(real(tick-tick0)/real(trate).gt.tlim) cycle
          if(deep_k.gt.1 .and. im.gt.NMODEL .and. .not.(lcavg .and. im.eq.imcoh)) cycle !The networks were trained on single periods
          if(im.eq.imcoh) then
             if(ipass.ne.2) cycle
             call system_clock(tkc0)
             if(.not.allocated(dnr)) allocate(dnr(0:63,nsym,MAXCOHN))
             if(nap.ge.1 .and. .not.nocoha) then
                do k=1,COH_NAK
                   tap(k)=tmap(apval(1,k,1),APK(k),nf)
                enddo
                call fill_coh(cb(ic),cj(ic),cd(ic),densr,ncohn,ncohf,dnr,ta=tap)
             else if(lcavg) then
                if(ncfc.ge.NCAVG) cycle
                call fill_coh_avg(iand(iseq,1),cb(ic),cj(ic),cd(ic),densr,ncohn,dnr)
             else
                call fill_coh(cb(ic),cj(ic),cd(ic),densr,ncohn,ncohf,dnr)
             endif
             call system_clock(tkc1)
!$omp atomic
             tkcf=tkcf+tkc1-tkc0
!$omp atomic
             ncfc=ncfc+1
             dens=0.
             dens(0:63,:)=densr(:,:,1)
          else if(im.eq.impair) then
             if(ipass.ne.2) cycle
             if(npairf.gt.0) then
                call fill_pairs(cb(ic),cj(ic),cd(ic),dens,densf,densg,densc,lcoh)
                if(ldebug2 .and. lcoh) call genie(densc(:,:,1),ic,im+3,.true.)
                if(ldebug2 .and. lcoh) call genie(densc(:,:,2),ic,im+4,.true.)
                if(ldebug2) call genie(densf,ic,im+1,.true.)
                if(ldebug2) call genie(densg,ic,im+2,.true.)
             else
                call fill_pairs(cb(ic),cj(ic),cd(ic),dens)
             endif
          else
             call fill_ll(im,cb(ic),cj(ic),cd(ic),dens)
             call to_dens(dens,im)
          endif
          if(ldebug2) call genie(dens,ic,im,im.eq.impair)
! DUB-HF: the expected messages against the pair model, at the candidates inside the QSO window.
! Each is one hypothesis more per candidate: it has to stand out of what noise can do over
! nlist messages x the candidates of the deep pass x the alignments fill_pairs chose among
! (11 x 4 x 13 x 3 = 2^12.7), with the 13 bits of margin of the list.
          if(im.eq.impair .and. nlist.ge.1 .and. cb(ic).ge.b1 .and. cb(ic).le.b2) then
             do i1=1,nlist
                xl=0.
                do k=1,ndat/2
                   xl=xl+dens(16*ltone(idata(2*k-1),i1)+ltone(idata(2*k),i1),k)
                enddo
!$omp critical(dub2_lpair)
                if(xl.gt.xlbest) then
                   xlbest=xl
                   illp=i1
                   iclp=ic
                endif
!$omp end critical(dub2_lpair)
             enddo
          endif
! (a negative budget: no extra work in a crowd - that goes to the first model only)
          ok=.false.
          ih=0
          if(.not.aponly) call try(dens,merge(taucoh,merge(taupair,TAU,im.eq.impair),im.eq.imcoh),merge(-ncohb,merge(ibudget,-ibudget,im.eq.1)*merge(npairb,1,im.eq.impair),im.eq.imcoh),noap,apval(:,:,1),bloc,ok,im.eq.impair,merge(ncohr,0,im.eq.imcoh))
          if(.not.ok .and. ipass.eq.2 .and. (im.eq.1 .or. im.eq.3 .or. im.eq.impair)) then
             do ih=1,min(nap,2)                    !The same, assuming the first callsign
                call try(dens,merge(taucoh,merge(taupair,TAU,im.eq.impair),im.eq.imcoh)-NAPBITS+1,merge(5000,30000,aponly),apn,apval(:,:,ih),bloc,ok,im.eq.impair)
                ok=ok .and. aptype(bloc,ih)
                if(ok) exit
             enddo
          endif
! (submode A: the alignment fill_coh chose is the best of 24 by a sum over half-known symbols, and
! at the threshold it is often not the right one: the next ones get their turn)
          if(.not.ok .and. im.eq.imcoh .and. .not.aponly) then
             call system_clock(tkc0)
! (with the a-priori callsign its decodes come first, at its own ranks and then at the others:
! they are quick, and after six ranks of the search without it the time was up before their turn
! - 30 s, -27.5 dB: the right word had 74-97 bits at a rank of the callsign in 3 files of 16 and
! was not looked for)
             lapc=nap.ge.1 .and. .not.nocoha
             do ipa=merge(1,2,lapc),2
             do ii=1,ncohn+ncohf+merge(COH_NRA,0,ipa.eq.1)
                icr=ii
                if(ipa.eq.1) icr=merge(ncohn+ncohf+ii,ii-COH_NRA,ii.le.COH_NRA)
                dens(0:63,:)=densr(:,:,icr)
                if(ldebug2 .and. icr.gt.ncohn+ncohf) call genie(dens,ic,im+icr-1)
                ih=0
                if(ipa.eq.2 .and. icr.gt.1) then
                   if(ldebug2) call genie(dens,ic,im+icr-1)
                   ih=0
                   call try(dens,taucoh,-ncohb,noap,apval(:,:,1),bloc,ok,nrnd=ncohr)
                   if(ok) exit
                endif
! A word under the threshold.  The likelihoods above do not know the neighbours' tones; a
! codeword says what they are, and read with them the right word scores 8-24 bits more
! (coh_verify; 30 s, spread 0.5 Hz, -24.6 dB: the right word had the threshold in 13 files of
! 30 without and in 22 with).  So: the best word down to cohsub bits under the threshold, kept
! if it has the threshold when its own tones are the reference.
                if(cohsub.gt.0. .and. ipa.eq.2) then
                   call try(dens,taucoh-cohsub,-ncohb,noap,apval(:,:,1),bloc,ok)
                   if(ok) then
                      write(c77v,'(77i1)') bloc(1:77)
                      call dub2_gen(c77v,bloc(78),nvar,gtv)
                      vsc=coh_verify(dnr(:,:,icr),gtv,merge(ncohfw,ncohw,icr.gt.ncohn .and. icr.le.ncohn+ncohf),icr.gt.ncohn .and. icr.le.ncohn+ncohf)
                      if(ldebug2) write(0,'(a,i3,a,i2,a,f7.1)') 'dub2 coh word under the threshold: cand',ic,' rank',icr,' verified',vsc
                      ok=vsc.ge.taucoh+cohver
                      if(ok) exit
                   endif
                endif
! (the same two steps assuming the first callsign: NAPBITS-1 bits less to find)
                if(icr.le.ncohn .and. ipa.eq.1) dens(0:63,:)=densr(:,:,ncohn+ncohf+COH_NRA+icr)
                do ih=1,merge(min(nap,2),0,ipa.eq.1)
                   call try(dens,taucoh-NAPBITS+1-max(cohsub,0.),ncohab,apn,apval(:,:,ih),bloc,ok,nrnd=ncohar)
                   ok=ok .and. aptype(bloc,ih)
                   if(ok .and. cohsub.gt.0.) then
                      write(c77v,'(77i1)') bloc(1:77)
                      call dub2_gen(c77v,bloc(78),nvar,gtv)
                      vsc=coh_verify(dnr(:,:,icr),gtv,merge(ncohfw,ncohw,icr.gt.ncohn .and. icr.le.ncohn+ncohf),icr.gt.ncohn .and. icr.le.ncohn+ncohf)
                      if(ldebug2) write(0,'(a,i3,a,i2,a,f7.1)') 'dub2 coh AP word: cand',ic,' rank',icr,' verified',vsc
                      ok=vsc.ge.taucoh-NAPBITS+1+cohver
                   endif
                   if(ok) exit
                enddo
                if(ok) exit
             enddo
             if(ok) exit
             enddo
             call system_clock(tkc1)
!$omp atomic
             tkct=tkct+tkc1-tkc0
          endif
! (DUB-HF in fading: the same pairs with the likelihood of a signal whose level and phase wander)
          if(.not.ok .and. im.eq.impair .and. npairf.gt.0 .and. .not.aponly) then
             ih=0
             if(npairf.gt.1) call try(densf,taupair,ibudget*npairb,noap,apval(:,:,1),bloc,ok,.true.)
             if(.not.ok) call try(densg,taupair,ibudget*npairb,noap,apval(:,:,1),bloc,ok,.true.)   !(2 Hz: no reference holds)
! (two stations on one frequency that start together: each by its own phase)
             if(.not.ok .and. lcoh .and. .not.nocoh) call try(densc(:,:,1),taupair,ibudget*npairb,noap,apval(:,:,1),bloc,ok,.true.)
             if(.not.ok .and. lcoh .and. .not.nocoh) call try(densc(:,:,2),taupair,ibudget*npairb,noap,apval(:,:,1),bloc,ok,.true.)
          endif
          if(ok) then
!$omp critical(dub2_cmod)
             if(im.lt.cmod(ic)) then
                cmod(ic)=im
                cbits(:,ic)=bloc
                cdec(ic)=merge(0,1,ih.eq.0)
             endif
!$omp end critical(dub2_cmod)
          endif
       enddo
       if(ldebug2 .and. imcoh.gt.0 .and. ipass.eq.2) write(0,'(a,i4,a,f7.3,a,f7.3)') 'dub2 coh calls',ncfc,' cpu s',real(tkcf)/real(trate),' ranks 2+ cpu s',real(tkct)/real(trate)
       do ic=1,nc
          if(cdec(ic).lt.0) cycle
          bits=cbits(:,ic)
          call emit(cdec(ic),1,cb(ic),cj(ic),cd(ic))
          if(nvar.eq.6 .and. deep_k.eq.1 .and. .not.nosecond) call second_look(cb(ic),cj(ic),cd(ic))
          cj(ic)=-1
       enddo
              if(nlist.gt.0 .and. xlbest.gt.xltau .and. ndec.lt.maxdec) then
          if(.not.any(c77s(1:ndec).eq.lc77(illp)) .and. cj(iclp).ge.0) then
             ndec=ndec+1
             c77s(ndec)=lc77(illp)
             iflags(ndec)=0
             idecs(ndec)=3
             nuseds(ndec)=1
             dts(ndec)=cj(iclp)*hop/12000.0 - tnom
             f0s(ndec)=(ia+cb(iclp))*df
             snrs(ndec)=snr_of(ltone(:,illp),cb(iclp),cj(iclp),cd(iclp))
             eb(ndec)=cb(iclp)
             ej(ndec)=cj(iclp)
             ed(ndec)=cd(iclp)
             cj(iclp)=-1
          endif
       endif
    enddo

    if(iround.eq.1 .and. tres.gt.0.) then
       tlim=tlim+tres
       tres=0.
       call system_clock(tick)
       call dub2_set_deadline(tlim-real(tick-tick0)/real(trate))
    endif
    if(ldebug2) then
       call system_clock(tick)
       write(0,'(a,f7.3)') 'dub2 time decode passes',real(tick-tick0)/real(trate)
    endif
! Submode A: the expected messages read coherently.  All the tones of an expected message are
! known and the transmitter's phase is continuous, so its amplitudes add up over the whole frame
! (a steady signal) or over four symbols (fading): fill_coh with the tones given, at the NLCOH
! cells of the window where the message fits best symbol by symbol.  The score is what is left
! of it in bits after the alignments fill_coh chose among; it has to stand out of
! nlist x the cells of the window with the 13 bits of margin of the list.
    if(nvar.eq.5 .and. deep_k.eq.1 .and. .not.noacoh .and. iround.eq.1 .and. nlist.ge.1 .and. b2.ge.b1 .and. ndec.lt.maxdec) then
       nlc=0
       do i=1,NLCOH
          jb=maxloc(xcl)
          b=jb(1)-1
          j=jb(2)-1
          if(xcl(b,j).lt.-1.e29) exit
          nlc=i
          blc(i)=b
          jlc(i)=j
          xcl(b,j)=-1.e30
       enddo
!$omp parallel do private(densl,dnl) schedule(dynamic)
       do i=1,nlc
          call fill_coh(blc(i),jlc(i),dcl(blc(i),jlc(i)),densl,0,0,dnl,ltone(:,icl(blc(i),jlc(i))),qlc(i))
       enddo
! (the cells were chosen by the power in the message's tones, and noise that is strong there adds
! up to more as well: the count is all the cells of the window, not the NLCOH that were read)
       taul=log(2.0*nlist*real(b2-b1+1)*(j0max+1))/LN2+13.0+cohlst
       if(nlc.gt.0) then
          jb(1:1)=maxloc(qlc(1:nlc))
          i=jb(1)
          j=jlc(i)
          b=blc(i)
          if(ldebug2) write(0,'(a,f8.1,a,f6.1,a,i3)') 'dub2 list best',qlc(i),' threshold',taul,' cell',i
          if(qlc(i).gt.taul .and. .not.any(c77s(1:ndec).eq.lc77(icl(b,j)))) then
             ndec=ndec+1
             c77s(ndec)=lc77(icl(b,j))
             iflags(ndec)=0
             idecs(ndec)=3
             nuseds(ndec)=1
             dts(ndec)=j*hop/12000.0 - tnom
             f0s(ndec)=(ia+b)*df
             snrs(ndec)=snr_of(ltone(:,icl(b,j)),b,j,dcl(b,j))
             eb(ndec)=b
             ej(ndec)=j
             ed(ndec)=dcl(b,j)
          endif
       endif
    endif
! The best expected message, if it stands out of what noise can do over
! nlist messages x window cells x 2 models (13 bits of margin) and is not decoded yet
    if(iround.eq.1 .and. il.gt.0 .and. b2.ge.b1 .and. ndec.lt.maxdec) then
       taul=log(2.0*nlist*real(b2-b1+1)*(j0max+1))/LN2 + 13.0
       if(.not.nolistdrift) taul=taul+1.0
       if(wbest/LN2.gt.taul .and. .not.any(c77s(1:ndec).eq.lc77(il))) then
          ndec=ndec+1
          c77s(ndec)=lc77(il)
          iflags(ndec)=0
          idecs(ndec)=3
          nuseds(ndec)=1
          dts(ndec)=jl*hop/12000.0 - tnom
          f0s(ndec)=(ia+bl)*df
          snrs(ndec)=snr_of(ltone(:,il),bl,jl,dl)
          eb(ndec)=bl
          ej(ndec)=jl
          ed(ndec)=dl
       endif
    endif
! The second stage.  The normal search has nothing more to give and there is time left: now,
! once, the wrong-clock range (frames that start up to 3 s early or 7 s late) and the wide
! drift range.  Their maps take twice as long as the normal ones even at every second time
! step (six times at every step), which is why they are not part of the first stage - in a crowded band the time goes to the stations that are where
! they should be - and they get that time on top of the limit, up to a tenth of the period.
    lextnew=.false.
! (not in the pass over the audio with the decoded stations taken out: the first pass has been there)
    if(ndec.eq.nbefore .and. .not.lext .and. iround.lt.nrounds .and. deep_k.eq.1 .and. .not.sub_on .and.  &
         (npre+npost.gt.0 .or. ndr.gt.ndrfull)) then
       call system_clock(tick)
! (on a busy computer the first maps take most of the budget and nothing can be held back:
! the stage may then start up to 0.7 of their time past the limit, but not past the budget)
! (submode B: a call of its coherent model takes 0.9 s, five times that of A, and those started at the
! limit end the round past it: the stage never ran, or its maps took what was left of the budget -
! of the frames that begin 1 s early 3 in 30 were lost 3 dB above the threshold.  With nothing
! decoded there is nothing the program waits for: the stage runs late then.)
! (dev37h let the second stage of submode B run past the budget when nothing was decoded: every
! empty period then took 6.7 s of 3.2 at 30 s, its results came in the next transmission.  The
! normal range of B starts 1 s before the recording instead - see jn1 - and the clock rows keep
! 28-30 of 30.)
       lb2=.false.
       if(real(tick-tick0)/real(trate).lt.min(tlim+0.7*tsync1,tbud) .or. lb2) then
          lext=.true.
          lextnew=.true.
          tlim=max(tlim,min(real(tick-tick0)/real(trate)+3.0*tsync1+0.25,merge(1.e30,tbud,lb2)))
          call dub2_set_deadline(tlim-real(tick-tick0)/real(trate))
          cycle
       endif
    endif
    if(ndec.eq.nbefore .or. iround.eq.nrounds) exit  !Nothing new, or the last round
    call system_clock(tick)
    if(real(tick-tick0)/real(trate).gt.tlim) exit    !Out of time
    do n=nerased+1,ndec
       call erase(n)
    enddo
    nerased=ndec
    shadowed=.false.                          !New erasures: their shadows are searched when the quick pass runs dry
    enddo

    if(ldebug2) then
       call system_clock(tick)
       write(0,'(a,f7.3)') 'dub2 time rounds done',real(tick-tick0)/real(trate)
    endif
    if(deep_k.eq.1) call dub2_set_deadline(0.0)   !Accumulation, when switched on, has its own time
! Averaging over the periods of this T/R sequence
    if(allocated(llnow) .and. lnew) then
       key=[ntrperiod,mode_dub,nfqso,ntol,ndr]
       if(any(avg(iseq)%key.ne.key)) avg(iseq)%n=0
       avg(iseq)%key=key
       inwin=.false.
       do i=1,ndec
          if(abs(f0s(i)-nfqso).le.ntol+1.0) inwin=.true.
       enddo
       if(inwin) then
          avg(iseq)%n=0                            !Decoded on its own: start afresh
       else
          if(.not.allocated(avg(iseq)%ll)) allocate(avg(iseq)%ll(0:DUB2_Q-1,DUB2_NMAX,2,NAC,NAVG))
          do i=NAVG,2,-1
             avg(iseq)%ll(:,:,:,:,i)=avg(iseq)%ll(:,:,:,:,i-1)
             avg(iseq)%nc(:,i)=avg(iseq)%nc(:,i-1)
          enddo
          avg(iseq)%ll(:,:,:,:,1)=llnow
          avg(iseq)%nc(:,1)=nw
          avg(iseq)%n=min(avg(iseq)%n+1,NAVG)
          allocate(lsum(0:DUB2_Q-1,DUB2_NMAX))
          ok=.false.
          do nper=2,avg(iseq)%n                    !Two periods, then three
             do isync=1,2
                do ja=1,avg(iseq)%nc(isync,1)
                   do jc=1,avg(iseq)%nc(isync,2)
                      do je=1,merge(avg(iseq)%nc(isync,3),1,nper.eq.3)
                         lsum=avg(iseq)%ll(:,:,isync,ja,1) + avg(iseq)%ll(:,:,isync,jc,2)
                         if(nper.eq.3) lsum=lsum + avg(iseq)%ll(:,:,isync,je,3)
                         call to_dens(lsum,msync(isync))
                         call try(lsum,TAU+5.0,30000,noap,apval(:,:,1),bits,ok)
                         if(ok) then
                            call emit(0,nper,wb(ja,isync),wj(ja,isync),wd(ja,isync))
                         else if(nlist.gt.0) then  !Expected messages against the summed likelihoods
                            taul=log(54.0*nlist)/LN2 + 13.0
                            do i=1,nlist
                               x=0.
                               do k=1,ndat
                                  x=x + lsum(imap(ltone(idata(k),i),k,nf),k)
                               enddo
                               if(x.gt.taul .and. ndec.lt.maxdec) then
                                  ok=.true.
                                  ndec=ndec+1
                                  c77s(ndec)=lc77(i)
                                  iflags(ndec)=0
                                  idecs(ndec)=3
                                  nuseds(ndec)=nper
                                  dts(ndec)=wj(ja,isync)*hop/12000.0 - tnom
                                  f0s(ndec)=(ia+wb(ja,isync))*df
                                  snrs(ndec)=snr_of(ltone(:,i),wb(ja,isync),wj(ja,isync),wd(ja,isync))
                                  exit
                               endif
                            enddo
                         endif
                         if(ok) exit
                      enddo
                      if(ok) exit
                   enddo
                   if(ok) exit
                enddo
                if(ok) exit
             enddo
             if(ok) exit
          enddo
          if(ok) avg(iseq)%n=0
       endif
    endif
    if(lavg .and. deep_k.eq.1 .and. .not.sub_on .and. nvar.ne.5) call deep_pass
! Submode A: the decode of a period takes its whole budget (the search of fill_coh), and the
! accumulation never had its turn - 30 s, four periods 3 dB under the threshold: 0 sets of 10,
! the pass was not run once.  It comes late instead, as the second pass of DUB-HF does: the
! caller shows what there is and calls again (dub2_more).
! The early decode: the blurred pass and the drift pass now, inside its own time, and no late
! pass (whose results would come in the next transmission - the purpose of the early decode).
    if(learly .and. .not.sub_on) then
       inwin=.false.
       do i=1,ndec
          if(abs(f0s(i)-nfqso).le.ntol+1.0) inwin=.true.
       enddo
       if(.not.inwin .and. allocated(sblur)) then
          i=ndec
          dub2_blurend=dub_elapsed()+merge(0.5,1.0,ntrperiod.ge.60)*(dub2_hard-dub_elapsed())
          call blur_pass
          dub2_blurend=1.e30
          call dub_time_extend(dub2_hard-dub_elapsed())
          if(ndec.eq.i .and. ntrperiod.ge.60) call drift_pass
       endif
    endif
    if(lavg .and. deep_k.eq.1 .and. .not.sub_on .and. .not.blur_on .and. nvar.eq.5 .and. .not.learly) then
       inwin=.false.
       do i=1,ndec
          if(abs(f0s(i)-nfqso).le.ntol+1.0) inwin=.true.
       enddo
       if(inwin) deep(iand(iseq,1))%n=0            !Copied: start afresh
       call get_environment_variable('DUB2_NOLATE',envd,status=i)
! (the blurred pass too: at 15 s it never had its turn either - spread 5 Hz at -20 dB, 12 of 30 with
! it and without)
       dub2_more=.not.inwin .and. i.ne.0 .and. ndec.lt.maxdec .and.  &
            (deep(iand(iseq,1))%n.ge.2 .or. (allocated(sblur) .and.  &
            blur_z.ge.merge(merge(-1.e30,BLURZB,ntrperiod.ge.120),BLURZ2,nvar.eq.5)))
    endif
    if(deep_k.eq.1 .and. allocated(sblur) .and. .not.sub_on .and. .not.(nvar.eq.5 .and. lavg)) call blur_pass
    submore=.false.
    if(nvar.eq.6 .and. deep_k.eq.1 .and. .not.sub_on .and. .not.blur_on) then
       call sub_pass
       call get_environment_variable('DUB2_NOLATE',envd,status=i)
       dub2_more=submore .and. i.ne.0 .and. ndec.lt.maxdec
    endif
    return
45  continue
    if(nvar.eq.5) then                     !Submode A: the blurred pass and the accumulation
! (5 s a minute of period: at 300 s the blurred pass needs trials up to 64-128 symbol rates, ~0.8 s
! each - with 5 s it stopped at 32, and 300B at 13 Hz, -28.8 dB, decoded 0 of 6 instead of 3)
       x=min(DUB2_TLATE*max(1.0,ntrperiod/60.0),0.2*ntrperiod)
       call get_environment_variable('DUB2_TLATEX',envd,status=i)   !(tests: the late pass with more time)
       if(i.eq.0) read(envd,*,iostat=i) x
       call dub_time_extend(x)
       i=ndec
       if(allocated(sblur)) call blur_pass
       if(ndec.gt.i) then
          deep(iand(iseq,1))%n=0            !Copied: start afresh
          return
       endif
       call deep_pass
       if(ndec.eq.i .and. mode_dub.eq.2 .and. ntrperiod.ge.60) call drift_pass
       return
    endif
    if(nvar.ne.6) return
! In slices of 1.2 s, each a budget of its own for the passes inside it, while they bring new
! stations and DUB2_TLATE is not spent: a band with nothing more to give costs one slice.
    tslice=1.2
    call get_environment_variable('DUB2_TSLICE',envd,status=i)
    if(i.eq.0) read(envd,*,iostat=i) tslice
    do while(ndec.lt.maxdec)
       call system_clock(tick)
       tres=DUB2_TLATE-real(tick-tick0)/real(trate)
       if(tres.lt.0.3) exit
       call dub_time_extend(min(tslice,tres))
       nlate=ndec
       tlim=real(tick-tick0)/real(trate)+dub_left()
       call sub_pass
       if(ndec.eq.nlate) exit
    enddo

  contains

    subroutine sub_pass
! DUB-HF.  Erasing a decoded frame in the spectra (erase) takes with it every cell under the
! skirts of its tones: +-75 Hz around a station of +5 dB, and with them the weaker station
! 30 Hz away; of two stations on one frequency it takes the cells they share.  Here every
! decoded station is taken out of the audio instead: in each symbol its tone is a sinusoid of
! known frequency, whose amplitude and phase are the projection of the audio on it.  What is
! left - the skirts gone with the tone - is decoded once more, and again while that brings
! new stations (three times at most, and not past the time limit of the period).
      integer, parameter :: MD=100
      character(len=77) :: c2(MD)
      integer if2(MD),id2(MD),nu2(MD),nd2,npts,n,i,ipass,ndone,nleft,nft8
      real dt2(MD),f02(MD),sn2(MD),snrc
      real, allocatable :: xr(:)
      integer(c_int16_t), allocatable :: iw2(:)
      logical, allocatable :: done(:)
      character(len=8) envs
      call get_environment_variable('DUB2_NOSUB',envs,status=i)    !(a test: without this pass)
      if(i.eq.0) return
      npts=ntrperiod*12000
      allocate(xr(npts),iw2(npts),done(maxdec))
      xr=iwave(1:npts)
      done=.false.
      ndone=0
      submore=.false.
      do ipass=1,3
         call system_clock(tick)
         if(ipass.gt.1 .and. real(tick-tick0)/real(trate).gt.tlim) exit
         do nleft=ndone+1,ndec                 !The strongest first: its estimate is the cleanest
            n=maxloc(snrs(1:ndec),1,mask=.not.done(1:ndec))
            done(n)=.true.
            call take_out(xr,npts,c77s(n),iflags(n),f0s(n),dts(n),snrs(n),snrc)
! The spectra read a strong station low: the skirts of its own tones lift the noise level
! under it (+5 dB sent was reported as -2 dB, 0 as -5, -10 as -12).
            if(ipass.eq.1 .and. snrc.gt.-12.0 .and. snrc.gt.snrs(n)) snrs(n)=snrc
         enddo
         ndone=ndec
! On the FT8 frequencies the strongest things in the passband are FT8 signals: they are
! decoded by the FT8 chain of this program and taken out too (not shown, not logged).
         if(ipass.eq.1) then
            nft8=0
            call get_environment_variable('DUB2_NOFT8',envs,status=i)
            if(i.ne.0 .and. npts.eq.180000) call dub2_ft8out(xr,nfa,nfb,nft8)
            if(ldebug2) write(0,'(a,i4)') 'dub2 sub pass: FT8 signals taken out',nft8
            if(ndec.eq.0 .and. nft8.eq.0) return
         endif
         iw2=int(nint(max(-32767.0,min(32767.0,xr))),c_int16_t)
         sub_on=.true.
         call dub2_rx(iw2,ntrperiod,mode_dub,nfa,nfb,ndepth,max_drift,nfqso,ntol,nlist,lc77,nap,apc77,  &
              iseq,.false.,.false.,.false.,MD,nd2,c2,if2,id2,nu2,dt2,f02,sn2)
         sub_on=.false.
         if(ldebug2) write(0,'(a,i2,a,i3,a,i3)') 'dub2 sub pass',ipass,': taken out',ndone,', new',nd2
         do i=1,nd2
            if(ndec.ge.maxdec .or. any(c77s(1:ndec).eq.c2(i))) cycle
            ndec=ndec+1
            c77s(ndec)=c2(i)
            iflags(ndec)=if2(i)
            idecs(ndec)=id2(i)
            nuseds(ndec)=1
            dts(ndec)=dt2(i)
            f0s(ndec)=f02(i)
            snrs(ndec)=sn2(i)
         enddo
         submore=ndec.gt.ndone
         if(ndec.eq.ndone) exit
      enddo
    end subroutine sub_pass

    subroutine take_out(xr,npts,c77,iflag,f0,dt,snr,snrc)
! Subtract from xr the frame of message c77 found with tone 0 at f0 Hz and starting dt s after
! the nominal time.  The decoder knows frequency and time to a quarter of a tone and an eighth
! of a symbol; a tone taken out that far off would leave a tenth of itself behind, so both
! are first refined (the largest energy of the projections).
      integer, intent(in) :: npts,iflag
      real, intent(inout) :: xr(npts)
      character(len=77), intent(in) :: c77
      real, intent(in) :: f0,dt,snr
      real, intent(out) :: snrc              !SNR in 2500 Hz from the amplitudes of the whole symbols
      integer, parameter :: KF=4,KT=2
      integer it(DUB2_NSYMMAX),t0,kf1,kt1,i,k,k1,k2,m,ibest(2),nseg,is,ka,kb,tfine,nfull
      real e(-KF:KF,-KT:KT),fstep,ffine,em,ep,e0
      real(8) w
      real var1,var2,vn
      complex(8) a,a2,z,dz
      character(len=8) envs
      call dub2_gen(c77,iflag,nvar,it)
      t0=nint((dt+merge(0.5,1.0,ntrperiod.le.30))*12000.0)
      fstep=df/4.0
!$omp parallel do collapse(2) private(kf1,kt1,i,k,k1,k2,w,a,z,dz)
      do kt1=-KT,KT
         do kf1=-KF,KF
            e(kf1,kt1)=0.
            do i=1,nsym
               k1=t0+kt1*hop/4+(i-1)*nsps+1
               k2=min(npts,k1+nsps-1)
               k1=max(1,k1)
               if(k2-k1.lt.nsps/2) cycle
               w=6.283185307179586d0*(f0+kf1*fstep+it(i)*stride*df)/12000.d0
               dz=cmplx(cos(w),-sin(w),8)
               z=(1.d0,0.d0)
               a=(0.d0,0.d0)
               do k=k1,k2
                  a=a+xr(k)*z
                  z=z*dz
               enddo
               e(kf1,kt1)=e(kf1,kt1)+real(a*conjg(a))/real(k2-k1+1)
            enddo
         enddo
      enddo
      ibest=maxloc(e)
      kf1=ibest(1)-KF-1
      kt1=ibest(2)-KT-1
! Between the grid points.  A start off by x samples puts x samples of every symbol on the
! neighbouring symbol's tone: the energy falls in a straight line either side of the true
! start (a tent), and the lines through the three points around the best give it; 5 ms off
! would leave -18 dB of a strong station spread over the band.  In frequency the top is a
! parabola.
      tfine=t0+kt1*hop/4
      ffine=f0+kf1*fstep
      e0=e(kf1,kt1)
      if(abs(kt1).lt.KT) then
         em=e(kf1,kt1-1)
         ep=e(kf1,kt1+1)
         if(e0-min(em,ep).gt.0.) tfine=tfine+nint(0.5*(hop/4)*(ep-em)/(e0-min(em,ep)))
      endif
      if(abs(kf1).lt.KF) then
         em=e(kf1-1,kt1)
         ep=e(kf1+1,kt1)
         if(2.0*e0-em-ep.gt.0.) ffine=ffine+0.5*fstep*(ep-em)/(2.0*e0-em-ep)
      endif
! One amplitude per symbol, or one per half or quarter of it?  A steady station needs one, and
! shorter pieces take more of whoever shares the frequency (measured: a -22 dB station 20 Hz
! from a steady +15 dB one, 25 of 30 with whole symbols, 16 with halves).  A fading station
! leaves too much behind unless it is followed inside the symbol (+5 dB fading at 1 Hz, -18 dB
! 30 Hz away: 17 of 30 with whole symbols, 25 with halves).  The two halves of every symbol
! tell which it is: var = |a1-a2|^2 / |a1+a2|^2 over the frame.
      var1=0.
      var2=0.
      nfull=0
      do i=1,nsym
         k1=tfine+(i-1)*nsps+1
         k2=min(npts,k1+nsps-1)
         k1=max(1,k1)
         m=k2-k1+1
         if(m.lt.nsps) cycle
         w=6.283185307179586d0*(ffine+it(i)*stride*df)/12000.d0
         dz=cmplx(cos(w),-sin(w),8)
         z=(1.d0,0.d0)
         a=(0.d0,0.d0)
         a2=(0.d0,0.d0)
         do k=k1,k1+m/2-1
            a=a+xr(k)*z
            z=z*dz
         enddo
         do k=k1+m/2,k2
            a2=a2+xr(k)*z
            z=z*dz
         enddo
         var1=var1+real((a-a2)*conjg(a-a2))
         var2=var2+real((a+a2)*conjg(a+a2))
         nfull=nfull+1
      enddo
! (measured: steady +5 dB 0.0003, fading 1 Hz 0.0065, 2 Hz 0.026; noise alone gives 0.009 at
! -10 dB and in proportion elsewhere)
! (a tone of amplitude A: |sum|^2 = (A*nsps/2)^2, power A^2/2; noise of variance v per sample:
! v*nsps in a bin of the raw spectra, v*2500/6000 in 2500 Hz.  The noise level is the lowest
! within +-300 Hz, where the station's own skirts do not reach.)
      snrc=-99.0
      if(nfull.gt.0 .and. allocated(nlev)) then
         i=nint(ffine/df)-ia
         vn=minval(nlev(max(0,i-384):min(nb-1,i+384+stride*nq)))/nsps
         if(vn.gt.0.) snrc=10.0*log10(max(2.0*var2/(real(nfull)*real(nsps)**2),1.e-20)*6000.0/(vn*2500.0))
      endif
      vn=0.009*10.0**((-10.0-snr)/10.0)
      nseg=1
      if(var1.gt.(0.003+3.0*vn)*var2) nseg=2
      if(var1.gt.(0.05+3.0*vn)*var2) nseg=4
      call get_environment_variable('DUB2_SUBSEG',envs,status=i)   !(calibration)
      if(i.eq.0) read(envs,*,iostat=i) nseg
      if(ldebug2) write(0,'(a,f8.1,a,f6.1,a,f7.4,a,i2)') 'dub2 take out f',ffine,' snr',snr,' var',var1/max(var2,1.e-9),' pieces',nseg
      do i=1,nsym
         k1=tfine+(i-1)*nsps+1
         k2=min(npts,k1+nsps-1)
         k1=max(1,k1)
         m=k2-k1+1
         if(m.lt.8) cycle
         w=6.283185307179586d0*(ffine+it(i)*stride*df)/12000.d0
! With fading the amplitude changes inside a symbol, and what one amplitude per symbol leaves
! of a strong station still covers a weak one: a strong station is taken out in halves or
! quarters of a symbol (the weaker it is, the less its fading matters, and the more a short
! piece would take of somebody else on the same frequency).
         do is=1,nseg
            ka=k1+((is-1)*m)/nseg
            kb=k1+(is*m)/nseg-1
            dz=cmplx(cos(w),-sin(w),8)
            z=cmplx(cos(w*(ka-k1)),-sin(w*(ka-k1)),8)
            a=(0.d0,0.d0)
            do k=ka,kb
               a=a+xr(k)*z
               z=z*dz
            enddo
            a=2.d0*a/(kb-ka+1)
            z=cmplx(cos(w*(ka-k1)),sin(w*(ka-k1)),8)
            dz=conjg(dz)
            do k=ka,kb
               xr(k)=xr(k)-real(a*z)
               z=z*dz
            enddo
         enddo
      enddo
    end subroutine take_out

    real function quart(x,n)
! Lower quartile of x(1:n), by bisection
      integer, intent(in) :: n
      real, intent(in) :: x(n)
      real lo,hi,mid
      integer it
      lo=minval(x)
      hi=maxval(x)
      do it=1,24
         mid=0.5*(lo+hi)
         if(4*count(x.lt.mid).lt.n) then
            lo=mid
         else
            hi=mid
         endif
      enddo
      quart=0.5*(lo+hi)
    end function quart

    real function lowhalf(x,n)
! Mean of the lower half of x(1:n)
      integer, intent(in) :: n
      real, intent(in) :: x(n)
      real lo,hi,mid
      integer it
      lo=minval(x)
      hi=maxval(x)
      do it=1,24
         mid=0.5*(lo+hi)
         if(2*count(x.lt.mid).lt.n) then
            lo=mid
         else
            hi=mid
         endif
      enddo
      lowhalf=sum(x,mask=x.le.hi)/max(1,count(x.le.hi))
    end function lowhalf

    subroutine deep_put
! Keep this period's spectra of the window around the QSO frequency.
      integer iaw,ibw,nslot,k,is
      is=iand(iseq,1)
      iaw=max(ia,nint((nfqso-ntol)/df)-8*PAD)
      ibw=min(ib,nint((nfqso+ntol)/df)+stride*(nq-1)+8*PAD)
      if(ibw-iaw.lt.stride*(nq-1)) return
      nslot=min(NDEEPMAX,int(3.0e8/(4.0*real(ibw-iaw+1)*nfr0)))     !At most 300 MB per T/R sequence
      if(nslot.lt.2) return
      if(any(deep(is)%key.ne.[ntrperiod,mode_dub,iaw,ibw,nfr0])) then
         deep(is)%n=0
         if(allocated(deep(is)%s)) deallocate(deep(is)%s)
      endif
      deep(is)%key=[ntrperiod,mode_dub,iaw,ibw,nfr0]
      if(.not.allocated(deep(is)%s)) allocate(deep(is)%s(0:ibw-iaw,0:nfr0-1,nslot))
      do k=min(deep(is)%n,nslot-1),1,-1
         deep(is)%s(:,:,k+1)=deep(is)%s(:,:,k)
         deep(is)%off(k+1)=deep(is)%off(k)
         deep(is)%offdx(k+1)=deep(is)%offdx(k)
      enddo
      deep(is)%s(:,:,1)=s(iaw-ia:ibw-ia,:)
      if(nvar.eq.5) then
         if(allocated(deep(is)%w)) then
            if(size(deep(is)%w,1).ne.npts .or. size(deep(is)%w,2).ne.nslot) deallocate(deep(is)%w)
         endif
         if(.not.allocated(deep(is)%w)) allocate(deep(is)%w(npts,nslot))
         do k=min(deep(is)%n,nslot-1),1,-1
            deep(is)%w(:,k+1)=deep(is)%w(:,k)
         enddo
         deep(is)%w(:,1)=iwave(1:npts)
      endif
      deep(is)%off(1)=deep_off
      deep(is)%offdx(1)=deep_offdx
      deep(is)%n=min(deep(is)%n+1,nslot)
    end subroutine deep_put

    subroutine blur_put
! Keep the spectra around the QSO frequency as they are before anything is erased in them.
! That pass costs three more searches, and is for a signal smeared over several tones - a strong
! one, or nothing of it could be decoded.  So it is run only when there is power to explain:
! blur_z is the mean of the band of one signal (all tones, the whole period), the largest over
! the frequencies within F Tol, against the quietest quarter of such bands in the passband, in
! standard deviations of that mean for noise alone.  An empty period then costs one search.
      integer iaw,ibw,w,i,b,b1,b2,it
      character(len=8) envb
      integer st
      real(8), allocatable :: cs(:)
      real, allocatable :: q(:)
      real lo,hi,mid,ref
      if(allocated(sblur)) deallocate(sblur)
      crowd_z=1.e30
      crowdthr=CROWDZ
      call get_environment_variable('DUB2_CROWDZ',envb,status=st)   !(calibration)
      if(st.eq.0) read(envb,*,iostat=st) crowdthr
      w=stride*nq
      if(nb.gt.w) then
         allocate(cs(0:nb),q(0:nb-w))
         cs(0)=0.d0
         do i=0,nb-1
            cs(i+1)=cs(i)+sum(s(i,0:nfr0-1))
         enddo
         do b=0,nb-w
            q(b)=real((cs(b+w)-cs(b))/(dble(w)*nfr0))
         enddo
         lo=minval(q)                         !The lower quartile, by bisection
         hi=maxval(q)
         do it=1,20
            mid=0.5*(lo+hi)
            if(4*count(q.lt.mid).lt.size(q)) then
               lo=mid
            else
               hi=mid
            endif
         enddo
         ref=min(lo,1.0)                      !(a passband one signal wide: the noise level itself)
         crowd_z=(maxval(q)/ref-1.0)*sqrt(real(w/PAD)*real(nfr0/NSTEP))
         if(ldebug2) write(0,'(a,f8.2)') 'dub2 crowd gate: z',crowd_z
      endif
      call get_environment_variable('DUB2_NOBLUR',envb,status=st)
      if(st.eq.0) return
      iaw=max(ia,nint((nfqso-ntol)/df)-8*PAD)
      ibw=min(ib,nint((nfqso+ntol)/df)+stride*(nq-1)+8*PAD)
      if(ibw-iaw.lt.stride*(nq-1)) return
      blur_z=1.e30
      if(nb.gt.w) then
         b1=max(0,min(nb-w,nint((nfqso-ntol)/df)-ia))
         b2=max(0,min(nb-w,nint((nfqso+ntol)/df)-ia))
         blur_z=(maxval(q(b1:b2))/ref-1.0)*sqrt(real(w/PAD)*real(nfr0/NSTEP))
         if(ldebug2) write(0,'(a,f8.2,a,f7.4)') 'dub2 blur gate: z',blur_z,' ref',ref
         call get_environment_variable('DUB2_BLURZ',envb,status=st)   !(calibration: print it always)
         if(st.eq.0) write(0,'(a,f8.2,a,f7.4)') 'dub2 blur gate: z',blur_z,' ref',ref
      endif
      allocate(sblur(0:ibw-iaw,0:nfr0-1))
      sblur=s(iaw-ia:ibw-ia,:)
      blur_ia=iaw
    end subroutine blur_put

    subroutine blur_pass
! No decode at the QSO frequency: a Doppler spread of several tone spacings leaves a fraction of
! a tone's energy in its own cell.  The mean of the cells over m tone spacings holds it all, and
! is distributed as the mean of m periods is, so the nested call for accumulated periods decodes
! it.  Neighbouring tones then share most of their cells: the code has to tell them apart.
      integer, parameter :: MD=4
      character(len=77) :: c2(MD)
      integer if2(MD),id2(MD),nu2(MD),nd2,m,i,k,h,nbw,lo,hi
      real dt2(MD),f02(MD),sn2(MD),w,sw
      logical lb                                 !Submode B
      logical lw                                 !The A frame (A, B): weighted cells, trials up to mmax
      integer mmax
      real wk(-70*PAD:70*PAD),x,c2s,cws
      integer j,l,ntry
      character(len=8) envm,mlist
      character(len=16) envb,valb
      real z2,z4
! Measured (dub28, dubsim 30A spread 3 and 5 Hz, 30B 10 Hz, true -6, -9, -12 dB, 50 decodes): the report
! read 1.0 dB low after m=2 and 1.8-2.5 dB low after m=4.  m=8 did not occur there: 3.0 is extrapolated.
      real, parameter :: blurdb(4)=[1.0,2.2,0.0,3.0]   !m=2,4,(6),8
      z2=BLURZ2
      z4=BLURZ4
      call get_environment_variable('DUB2_BLURZT',envm,status=i)   !(calibration)
      if(i.eq.0) read(envm,*) z2,z4
      if(nvar.eq.6) z2=max(z2,3.0)        !(over 2.7 kHz noise reaches 2.5 sigma, and the pass costs 0.4 s)
      lb=nvar.eq.5 .and. mode_dub.eq.2
      lw=nvar.eq.5
! (submode B is the letter for a spread signal, and at its threshold the power of the band is
! 1.6-2.3 sigmas: the pass is not held back by it.  Nor that of A since dub37, which holds 5 Hz:
! 300 s at 5 Hz the band was 2.9 sigmas, under BLURZ4, and the pass stopped after m=2)
      if(lw .and. i.ne.0) then
         z2=merge(-1.e30,BLURZB,ntrperiod.ge.120)   !(from 120 s: always)
         z4=z2
      endif
      if(blur_z.lt.z2) return
      do i=1,ndec
         if(abs(f0s(i)-nfqso).le.ntol+1.0) return
      enddo
      ntry=0
      nbw=size(sblur,1)
      if(allocated(deep_s)) deallocate(deep_s)
      allocate(deep_s(0:nbw-1,0:nfr0-1))
      call get_environment_variable('DUB2_BLURM',envm,status=i)
      mlist='248'
      if(i.eq.0) mlist=envm
! (the A frame: 2, 4, 8 ... symbol rates up to the largest spread of the letter's bands - A 5 Hz,
! B 13 Hz, the operator's measurements - at this period: B 120 s 64, 300 s 128)
      lw=nvar.eq.5
      mmax=8
      if(lw) then
         mmax=2
         do while(mmax.lt.merge(13.0,5.0,lb)*ts .and. mmax.lt.128)
            mmax=2*mmax
         enddo
      endif
      do m=2,merge(mmax,merge(16,8,lb),lw),2
         if(lw) then
            if(iand(m,m-1).ne.0) cycle
         else
            if(m.eq.6 .or. (m.gt.8 .and. m.lt.16)) cycle
            if(index(mlist,char(48+m)).eq.0) cycle
         endif
         if(m.ge.4 .and. blur_z.lt.z4) exit
         h=m*stride/2
! (submode B: the spread is a part of its tone spacing - the mean over m symbol rates, as in A)
         if(lw) then
! The spread of dubsim (and of the Moon's limb, near enough): a Lorentzian of half-power width
! m/3 symbol rates cut at m/2 either side, seen through the window of a symbol (sinc^2, a cell
! is 1/PAD of a symbol rate).  At the threshold a cell holds less signal than noise, and then
! the cells are best weighted by the signal they hold.  wk: these weights; the pass decodes
! the weighted mean as the mean of as many periods as it has independent cells.
            h=m*PAD/2+2*PAD
            wk=0.
            do k=-m*PAD/2,m*PAD/2
               x=6.0*k/real(m*PAD)
               w=max(1.111/(1.0+x*x)-0.1,0.0)
               do j=-2*PAD,2*PAD
                  x=3.1415927*j/real(PAD)
                  if(j.eq.0) then
                     wk(k+j)=wk(k+j)+w
                  else
                     wk(k+j)=wk(k+j)+w*(sin(x)/x)**2
                  endif
               enddo
            enddo
! (a cell that fades holds signal g times the noise with weight g/(1+g): flatter than the signal
! itself where a cell has more signal than noise.  At the threshold the energy of a symbol is
! 7 + 0.35 m times the noise density, 8.5-11 dB.  A model of the frame, bench/bfade.py: 0.3 dB at
! a spread of 8 symbol rates, 0.2 dB at 16; twice or half that level costs 0.1-0.2 dB.)
            cws=sum(wk(-h:h))
            wk=(7.0+0.35*m)*PAD*wk/cws
            wk=wk/(1.0+wk)
            cws=sum(wk(-h:h))
            c2s=0.
            do k=-h,h
               do l=-h,h
                  x=3.1415927*(k-l)/real(PAD)
                  if(k.eq.l) then
                     c2s=c2s+wk(k)*wk(l)
                  else
                     c2s=c2s+wk(k)*wk(l)*(sin(x)/x)**2
                  endif
               enddo
            enddo
         endif
         do i=0,nbw-1
            lo=max(0,i-h)
            hi=min(nbw-1,i+h)
            deep_s(i,:)=0.
            sw=0.
            do k=lo,hi
               w=1.0
               if(lw) w=wk(k-i)
               sw=sw+w
               deep_s(i,:)=deep_s(i,:)+w*sblur(k,:)
            enddo
            deep_s(i,:)=deep_s(i,:)/sw
         enddo
! (an early decode: each trial left an equal slice of the time up to dub2_blurend)
         if(dub2_blurend.lt.1.e29) then
            ntry=ntry+1
            call dub_time_extend((dub2_blurend-dub_elapsed())/max(1,nint(log(real(mmax))/log(2.0))-ntry+1))
         endif
         if(dub_left().lt.0.) exit           !Out of time, before deep_k is set (as in deep_pass)
         deep_k=m
         if(lw) deep_k=max(2,nint(cws*cws/c2s))
         if(ldebug2 .and. lw) write(0,'(a,i4,a,i3)') 'dub2 blurred pass: spread',m,' symbol rates, cells',deep_k
         deep_ia=blur_ia
         deep_ib=blur_ia+nbw-1
         blursc_now=BLURSC
         write(envb,'(a,i0)') 'DUB2_BLURSC',m
         call get_environment_variable(trim(envb),valb,status=k)
         if(k.eq.0) read(valb,*,iostat=k) blursc_now
         blur_on=.true.
         call dub2_rx(iwave,ntrperiod,mode_dub,nfa,nfb,ndepth,0,nfqso,ntol,nlist,lc77,nap,apc77,  &
              iseq,.false.,.false.,.false.,MD,nd2,c2,if2,id2,nu2,dt2,f02,sn2)
         blur_on=.false.
         deep_k=1
         do i=1,nd2
            if(ndec.ge.maxdec .or. any(c77s(1:ndec).eq.c2(i))) cycle
            if(abs(f02(i)-nfqso).gt.ntol+1.0) cycle
            ndec=ndec+1
            c77s(ndec)=c2(i)
            iflags(ndec)=if2(i)
            idecs(ndec)=id2(i)
            nuseds(ndec)=1
            dts(ndec)=dt2(i)
            f0s(ndec)=f02(i)
! The report of a blurred pass reads the energy of one tone spread over m spacings with the noise
! of m cells: it came out 1-2.5 dB low (dub21).  BLURDB, measured on dubsim files (dub28).
            snrs(ndec)=sn2(i)+blurdb(min(m/2,4))
            if(ldebug2) write(0,'(a,i2,a,f6.1)') 'dub2 blurred pass m',m,' snr',sn2(i)
         enddo
         if(nd2.gt.0) exit
      enddo
      deallocate(deep_s)
    end subroutine blur_pass

    subroutine drift_pass
! Submode B, 60 s and longer: a transmitter, or a Doppler shift nobody corrects, that moves the
! frame by more than the search follows (40 symbol rates over the frame: 30 Hz/min at 60 s, 7 at
! 120 s, 1 at 300 s), and smears every tone over its neighbours on the way.  The drift is taken out
! of the audio instead - in steps of DRSTEP symbol rates over the frame, the slow drifts first,
! turning about the middle of the period - and what is left is decoded as a period of its own,
! around the QSO frequency only, while there is time (DRTIME of the period).
      integer, parameter :: MD=4
      real, parameter :: DRSTEP=48.0, DRTIME=0.25
      real tsl,tend,tst,t0s
      character(len=77) :: c2(MD)
      integer if2(MD),id2(MD),nu2(MD),nd2,n,i,k,kk,ka,kb
      real dt2(MD),f02(MD),sn2(MD),r
      real(8) t,ph,pi
      integer(c_int16_t), allocatable :: iw2(:)
      character(len=8) envs
      call get_environment_variable('DUB2_NODRP',envs,status=i)    !(a test: without this pass)
      if(i.eq.0) return
      tend=min(dub_elapsed()+DRTIME*ntrperiod,dub2_hard)
! (each drift a slice of its own: a nested call that finds nothing takes all the time it is given)
      tsl=0.01*ntrperiod
      call get_environment_variable('DUB2_DRSL',envs,status=i)     !(calibration)
      if(i.eq.0) read(envs,*,iostat=i) tsl
      pi=4.d0*atan(1.d0)
      n=ntrperiod*12000
      if(allocated(zdr)) then
         if(size(zdr).ne.n) deallocate(zdr)
      endif
      if(.not.allocated(zdr)) allocate(zdr(n))
      allocate(iw2(n))
      zdr=iwave(1:n)
      call four2a(zdr,n,1,-1,1)
      zdr(2:n/2)=2.0*zdr(2:n/2)/n
      zdr(1)=zdr(1)/n
      zdr(n/2+1:n)=0.
      call four2a(zdr,n,1,1,1)
      r=DRSTEP*(12000.0/nsps)/(nsym*nsps/12000.0)        !Hz/s a step
      ka=max(nfa,nfqso-ntol-20)
      kb=min(nfb,nfqso+ntol+nint(64.0*dub2_kmult(ntrperiod,mode_dub)*12000.0/nsps)+20)
      tst=tsl
      do kk=2,61
         k=kk/2
         if(mod(kk,2).eq.1) k=-k
! (no time for one more: a step takes its slice or, with the decodes that cannot be cut short, more
! - 2 s of a slice of 1.2 at 120 s - so the longest step yet is what one more needs)
         if(tend-dub_elapsed().lt.tst) exit
         t0s=dub_elapsed()
         do i=1,n
            t=(i-0.5d0*n)/12000.d0
            ph=pi*r*k*t*t
            iw2(i)=int(nint(max(-32767.0,min(32767.0,real(zdr(i)*cmplx(cos(ph),-sin(ph)))))),c_int16_t)
         enddo
         call dub_time_extend(min(tsl,dub2_hard-dub_elapsed()))
         sub_on=.true.
         call dub2_rx(iw2,ntrperiod,mode_dub,ka,kb,ndepth,1000,nfqso,ntol,nlist,lc77,nap,apc77,  &
              iseq,.false.,.false.,.false.,MD,nd2,c2,if2,id2,nu2,dt2,f02,sn2)
         sub_on=.false.
         tst=max(tst,dub_elapsed()-t0s)
         if(ldebug2) write(0,'(a,f7.1,a,i2,a,f6.2)') 'dub2 drift pass:',60.0*r*k,' Hz/min, decoded',nd2,', time left',tend-dub_elapsed()
         do i=1,nd2
            if(ndec.ge.maxdec .or. any(c77s(1:ndec).eq.c2(i))) cycle
            if(abs(f02(i)-nfqso).gt.ntol+1.0) cycle
            ndec=ndec+1
            c77s(ndec)=c2(i)
            iflags(ndec)=if2(i)
            idecs(ndec)=id2(i)
            nuseds(ndec)=1
            dts(ndec)=dt2(i)
            f0s(ndec)=f02(i)
            snrs(ndec)=sn2(i)
         enddo
         if(nd2.gt.0) exit
      enddo
    end subroutine drift_pass

    subroutine deep_pass
! No decode at the QSO frequency in this period: decode the mean of the last 2, 4, 8 periods.
      integer, parameter :: MD=4
      character(len=77) :: c2(MD)
      integer if2(MD),id2(MD),nu2(MD),nd2,is,kk,ip,ipp,ih,isl,k,sh,nbw,lo,hi,i,slp,sl
      real dt2(MD),f02(MD),sn2(MD)
      character(len=8) envp
      logical noprobe
      is=iand(iseq,1)
      call get_environment_variable('DUB2_NOPROBE',envp,status=i)
      noprobe=i.eq.0
      do i=1,ndec
         if(abs(f0s(i)-nfqso).le.ntol+1.0) deep(is)%n=0        !Copied: start afresh
      enddo
      if(deep(is)%n.lt.2 .or. .not.allocated(deep(is)%s)) return
      if(any(deep(is)%key(1:2).ne.[ntrperiod,mode_dub]) .or. deep(is)%key(5).ne.nfr0) return
      nbw=deep(is)%key(4)-deep(is)%key(3)+1
      if(allocated(deep_s)) deallocate(deep_s)
      allocate(deep_s(0:nbw-1,0:nfr0-1))
      do ipp=1,4
! (submode A: the most periods first - each nested call takes most of the time that is left)
         ip=merge(5-ipp,ipp,nvar.eq.5)
         kk=2**ip
         if(ip.eq.4) kk=deep(is)%n                             !All there is, if not a power of two
         if(kk.gt.deep(is)%n .or. (ip.eq.4 .and. iand(kk,kk-1).eq.0)) cycle
         do ih=0,1
            if(ih.eq.1 .and. all(deep(is)%offdx(1:kk).eq.0.0)) cycle
! The DX station's own Doppler change between periods is known only from its locator; without
! one (ih=0) a probe of the pilots finds the slope that lines the periods up (dub28), and the
! slopes around it are tried after 0, +1, -1 bins per period.
            slp=0
            if(ih.eq.0 .and. .not.noprobe) slp=probe_slope(is,kk,nbw,min(40,max(2,nint(2.5/df))))
            do isl=0,merge(5,2,abs(slp).gt.1)                  !Residual slope: 0, +1, -1, then slp, slp+1, slp-1
               sl=merge(0,3-2*isl,isl.eq.0)
               if(isl.ge.3) sl=slp+merge(0,9-2*isl,isl.eq.3)
               if(isl.ge.3 .and. abs(sl).le.1) cycle            !(tried already)
               deep_s=0.
               do k=1,kk
                  sh=nint((deep(is)%off(k)-deep(is)%off(1) + ih*(deep(is)%offdx(k)-deep(is)%offdx(1)))/df)  &
                       + (k-1)*sl
                  deep_sh(k)=sh
                  lo=max(0,-sh)
                  hi=min(nbw-1,nbw-1-sh)
                  deep_s=deep_s+1.0                            !Noise level where a shifted period has no data
                  if(hi.ge.lo) deep_s(lo:hi,:)=deep_s(lo:hi,:) + deep(is)%s(lo+sh:hi+sh,:,k) - 1.0
               enddo
               deep_s=deep_s/kk
! Out of time (lib/dub/dub_time.f90): leave before deep_k is set, or the next period's
! dub2_rx would take itself for a nested call and read the freed deep_s (dub30: SIGSEGV).
               if(dub_left().lt.0.) then
                  deallocate(deep_s)
                  return
               endif
               deep_k=kk
               deep_ia=deep(is)%key(3)
               deep_ib=deep(is)%key(4)
               call dub2_rx(iwave,ntrperiod,mode_dub,nfa,nfb,ndepth,0,nfqso,ntol,nlist,lc77,nap,apc77,  &
                    iseq,.false.,.false.,.false.,MD,nd2,c2,if2,id2,nu2,dt2,f02,sn2)
               deep_k=1
               do i=1,nd2
                  if(ndec.ge.maxdec .or. any(c77s(1:ndec).eq.c2(i))) cycle
                  if(abs(f02(i)-nfqso).gt.ntol+1.0) cycle
                  ndec=ndec+1
                  c77s(ndec)=c2(i)
                  iflags(ndec)=if2(i)
                  idecs(ndec)=id2(i)
                  nuseds(ndec)=kk
                  dts(ndec)=dt2(i)
                  f0s(ndec)=f02(i)
                  snrs(ndec)=sn2(i)
                  deep(is)%n=0
               enddo
               if(deep(is)%n.eq.0) then
                  deallocate(deep_s)
                  return
               endif
            enddo
         enddo
      enddo
      deallocate(deep_s)
    end subroutine deep_pass

    real function topk(k)
! The k-th largest sync metric inside the window (b1..b2, jn1..jn2), by bisection on the value.
      integer, intent(in) :: k
      real lo,hi,mid
      integer it,jj2
      jj2=min(jn2,j0max)
      hi=maxval(met(b1:b2,jn1:jj2))
      lo=minval(met(b1:b2,jn1:jj2),mask=met(b1:b2,jn1:jj2).gt.-1.e29)
      if(hi.lt.-1.e29) then
         topk=1.e30
         return
      endif
      do it=1,30
         mid=0.5*(lo+hi)
         if(count(met(b1:b2,jn1:jj2).ge.mid).gt.k) then
            lo=mid
         else
            hi=mid
         endif
      enddo
      topk=lo
    end function topk

    integer function probe_slope(is,kk,nbw,smax)
! The slope, bins per period, that best lines up the pilot cells of the last kk periods inside
! the QSO window (cells clipped at 4, noise is 1), the own Doppler change already allowed for.
! Pilots of 8 periods at -33 dB in 60A stand some 10 sigma above noise at the right slope.
      integer, intent(in) :: is,kk,nbw,smax
      integer sl,k,b,j0,p,ii,jj,b1w,b2w,j0hi,sh0(NDEEPMAX)
      real sc,best,x
      best=-1.
      probe_slope=0
      b1w=max(0,nint((nfqso-ntol)/df)-deep(is)%key(3))
      b2w=min(nbw-1,nint((nfqso+ntol)/df)-deep(is)%key(3))
      j0hi=nfr0-1-NSTEP*(nsym-1)
      if(b2w.lt.b1w .or. j0hi.lt.0) return
      do k=1,kk
         sh0(k)=nint((deep(is)%off(k)-deep(is)%off(1))/df)
      enddo
      do sl=-smax,smax
         sc=-1.
!$omp parallel do private(b,j0,x,k,p,ii,jj) reduction(max:sc)
         do b=b1w,b2w
            do j0=0,j0hi
               x=0.
               do k=1,kk
                  do p=1,npil
                     ii=b+stride*ptone(p,nvar)+sh0(k)+(k-1)*sl
                     jj=j0+NSTEP*(ipilot(p,nvar)-1)
                     if(ii.lt.0 .or. ii.gt.nbw-1) cycle
                     x=x+min(deep(is)%s(ii,jj,k),4.0)
                  enddo
               enddo
               sc=max(sc,x)
            enddo
         enddo
         if(sc.gt.best .or. (sc.eq.best .and. abs(sl).lt.abs(probe_slope))) then
            best=sc
            probe_slope=sl
         endif
      enddo
    end function probe_slope

    logical function on_carrier(i,j)
! True if cell (i,j) lies on a straight line of comparably strong cells through four
! spectra a symbol apart.  (Three are not enough, and "comparably" is needed: a tone of
! ours leaves a weak, wide trace in the spectrum before or after its own, so that one
! point of the line comes free and noise finds another among the slopes tried.)
      integer, intent(in) :: i,j
      integer d,n
      real thr
      logical am,ap
      integer m
      logical line
      on_carrier=.true.
! Several strong stations on one frequency (callers answering a CQ) put some eight tones with
! their skirts into every spectrum, and four cells "comparably strong" (within 9 dB) in a line
! were then found by chance for most of the stations' own tones: four equal stations within
! 5 Hz gave 45 of 80 decodes at -22 dB, none at -16 dB - and 24 of 24 with no blanking at all.
! A carrier is there for longer than four symbols and is steadier than 9 dB: seven symbols in
! a line (three either side; outside the recording counts as there) within 6 dB of this cell.
      thr=max(CARTHR,0.25*s(i,j))
      do n=0,2*ncwmax                         !Slopes 0, 1, -1, 2, -2, ... quarter-bins per symbol
         d=(n+1)/2
         if(mod(n,2).eq.0) d=-d
         line=.true.
         do m=-3,3
            if(m.eq.0 .or. j+m*NSTEP.lt.0 .or. j+m*NSTEP.gt.nfr-1) cycle
            if(.not.strong(i+m*d,j+m*NSTEP,thr)) then
               line=.false.
               exit
            endif
         enddo
         if(line) return
         cycle
         am=strong(i-d,j-NSTEP,thr)
         ap=strong(i+d,j+NSTEP,thr)
         if(am .and. ap) then
            if(strong(i-2*d,j-2*NSTEP,thr) .or. strong(i+2*d,j+2*NSTEP,thr)) return
         else if(am) then                     !The last symbol of a carrier, or of the recording
            if(strong(i-2*d,j-2*NSTEP,thr)) then
               if(strong(i-3*d,j-3*NSTEP,thr)) return
            endif
         else if(ap) then                     !The first
            if(strong(i+2*d,j+2*NSTEP,thr)) then
               if(strong(i+3*d,j+3*NSTEP,thr)) return
            endif
         endif
      enddo
      on_carrier=.false.
    end function on_carrier

    logical function strong(i,j,thr)
! A cell of at least thr at (i,j), give or take half a bin.
      integer, intent(in) :: i,j
      real, intent(in) :: thr
      strong=.false.
      if(i.lt.0 .or. i.gt.nb-1 .or. j.lt.0 .or. j.gt.nfr-1) return
      strong=any(s(max(0,i-2):min(nb-1,i+2),j).ge.thr)
    end function strong

    integer function ioffs(ksym,id)
! Frequency offset (quarter-bins) of symbol ksym under drift hypothesis id.
      integer, intent(in) :: ksym,id
      ioffs=nint(id*DSTEP*real(ksym-1)/real(nsym-1))
    end function ioffs

    subroutine deplateau(m)
! Energy that is not a frame (a drifting carrier, another signal) lifts the metric of
! every alignment whose 1024-tone window contains it: a plateau hundreds of tones wide
! that would take all the candidate slots.  Rank alignments by their height above the
! local level instead: subtract the mean over +/-64 tones.
      real, intent(inout) :: m(0:nb0-1,0:j0max)
      real(8) :: p(0:nb0)
      real :: t(0:nb0-1)
      integer :: q(0:nb0)
      integer j,b,lo,hi
!$omp parallel do private(b,lo,hi,p,q,t)
      do j=0,j0max
! (the mean of the positions searched: in round 1 the rows outside the normal range are searched
! in the QSO window only, see lwx, and the rest of such a row says "not searched")
         p(0)=0.d0
         q(0)=0
         do b=0,nb0-1
            p(b+1)=p(b)
            q(b+1)=q(b)
            if(m(b,j).lt.-1.e29) cycle
            p(b+1)=p(b)+m(b,j)
            q(b+1)=q(b)+1
         enddo
         do b=0,nb0-1
            lo=max(0,b-64*stride)
            hi=min(nb0-1,b+64*stride)
            t(b)=m(b,j) - real((p(hi+1)-p(lo))/max(1,q(hi+1)-q(lo)))
         enddo
         m(:,j)=t
      enddo
    end subroutine deplateau

    subroutine erase(n)
! Put the noise level in the cells of decoded frame n, far enough around each tone
! to cover the skirts of a strong signal (they fall off as 1/(pi*x)**2, x in bins).
      integer, intent(in) :: n
      integer it(DUB2_NSYMMAX),i,b,j,jj,hw
      call dub2_gen(c77s(n),iflags(n),nvar,it)
      ehw(n)=0
      do i=1,nsym
         b=max(0,min(nb-1,eb(n)+stride*it(i)+ioffs(i,ed(n))))
         j=ej(n)+NSTEP*(i-1)
         hw=PAD*(2+int(sqrt(2.0*max(s(b,j),1.0))/3.14159))
         ehw(n)=max(ehw(n),hw)
         do jj=max(0,j-NSTEP+1),min(nfr-1,j+NSTEP-1)
            s(max(0,b-hw):min(nb-1,b+hw),jj)=1.0
         enddo
      enddo
    end subroutine erase

    subroutine shadow(n)
! A second signal on the same frequency and time as decoded frame n - or within the skirts
! just erased - has lost its pilots with them, and so the peak that marks its alignment.
! Its data tones are still there.  At the right fraction of a bin and of a symbol every data
! symbol has one strong cell among its 1024, whatever the shift in whole tones; so the best
! such fractions are found first, and then every whole-tone shift inside the erased skirts is
! given to the decoder, nearest first.
      integer, intent(in) :: n
      integer, parameter :: NPH=2
      integer f,dj,k,j,io,i,m,t,it,b,ip,im,imm
      real sc,top(NPH)
      integer tf(NPH),tj(NPH)
      logical ok1
      real shthr
      shthr=(log(real(nq))+2.27)*ndat        !Noise alone: ln(tones)+0.58 per symbol (7.5 for 1024), sigma 1.3
      top=shthr
      tf=0
      tj=0
      do dj=-(NSTEP-2),NSTEP-2
         j=ej(n)+dj
         if(j.lt.0 .or. j.gt.j0max) cycle
         do f=0,stride-1
            io=eb(n)+f
            if(io.gt.nb0-1) cycle
            sc=0.
            do k=1,ndat
               i=io+ioffs(idata(k),ed(n))
               if(i.lt.0 .or. i.gt.nb0-1) cycle
               sc=sc + maxval(s(i:i+stride*(nq-1):stride,j+NSTEP*(idata(k)-1)))
            enddo
            m=minloc(top,1)
            if(sc.le.top(m)) cycle
            top(m)=sc
            tf(m)=f
            tj(m)=dj
         enddo
      enddo
      if(abs(maxval(top)-shlast(n)).lt.0.5) return      !Nothing has changed around this frame
      shlast(n)=maxval(top)
      do ip=1,NPH
         if(top(ip).le.shthr) cycle
         do it=0,2*(ehw(n)/stride+1)
            t=(it+1)/2
            if(mod(it,2).eq.0) t=-t
            b=eb(n)+tf(ip)+stride*t
            j=ej(n)+tj(ip)
            if(b.lt.0 .or. b.gt.nb0-1) cycle
            if(ldebug2 .and. it.eq.0) write(0,'(a,i3,a,f8.2,a,f6.2,a,f7.1)') 'dub2 shadow of',n,' f',(ia+b)*df,  &
                 ' dt',j*hop/12000.0-tnom,' score',top(ip)
! (and the frame network, which reads the spectra as received: the station just erased is
! still in them, and so is every cell it shares with the one looked for)
            do imm=1,2+nn3                   !Steady and fading model, the network
               im=2*imm-1
               if(imm.eq.3) im=NMODEL+NNN+1
               if(imm.eq.3 .and. deep_k.gt.1) exit
               call fill_ll(im,b,j,ed(n),dens)
               call to_dens(dens,im)
               if(ldebug2) call genie(dens,-n,im)
! (full work at the very alignment of the erased frame, a quick look at its neighbours)
               call try(dens,TAU,merge(merge(20000,-20000,im.eq.1),-2000,it.eq.0),noap,apval(:,:,1),bloc,ok1)
               if(ok1) exit
            enddo
            if(.not.ok1) cycle
            bits=bloc
            call emit(0,1,b,j,ed(n))
            shlast(n)=-1.                    !Found one: look here again once it is erased
            return
         enddo
      enddo
    end subroutine shadow

    subroutine nnshadow(n)
! Callers answer on one frequency: a weaker station a few hertz and a fraction of a second
! from decoded frame n.  With the frame erased - its tones, their skirts, a symbol either side -
! the weaker one has lost its pilots and a quarter of its data cells, and its alignment makes
! no peak in the sync maps.  The frame network needs neither: it reads the spectra as received
! and tells the tones of the wanted station from the other's by where they start and end.
! What it does need is the alignment.  The fraction of a tone and the time are taken from the
! erased spectra (the sum over the data symbols of the strongest cell, as in shadow, but down
! to two sigma over noise and a symbol and a half either side); the shift in whole tones is
! tried: none, one, two.  Only inside the window of the QSO frequency, and once per frame: every
! look costs twenty runs of the network.
      integer, intent(in) :: n
      integer, parameter :: NP=4, NDJ=12
      real sc(0:stride-1,-NDJ:NDJ),thr
      integer f,dj,k,j,io,i,ip,it,t,b,jb(2),im,nd0,ih,iap
      logical ok1
      if(nnsdone(n)) return
      nnsdone(n)=.true.
      if(abs(f0s(n)-nfqso).gt.ntol+1.0) return
      sc=-1.e30
      do dj=-NDJ,NDJ
         j=ej(n)+dj
         if(j.lt.0 .or. j.gt.j0max) cycle
         do f=0,stride-1
            io=eb(n)+f
            if(io.gt.nb0-1) cycle
            sc(f,dj)=0.
            do k=1,ndat
               i=io+ioffs(idata(k),ed(n))
               if(i.lt.0 .or. i.gt.nb0-1) cycle
               sc(f,dj)=sc(f,dj) + maxval(s(i:i+stride*(nq-1):stride,j+NSTEP*(idata(k)-1)))
            enddo
         enddo
      enddo
      thr=(log(real(nq))+0.58)*ndat + 2.0*1.3*sqrt(real(ndat))
      im=NMODEL+NNN+1
      do ip=1,NP
         jb=maxloc(sc)
         f=jb(1)-1
         dj=jb(2)-1-NDJ
         if(sc(f,dj).le.thr) exit
         if(ldebug2) write(0,'(a,i3,a,f8.2,a,f6.2,a,f7.1,a,f7.1)') 'dub2 nnshadow of',n,' f',(ia+eb(n)+f)*df,  &
              ' dt',(ej(n)+dj)*hop/12000.0-tnom,' score',sc(f,dj),' thr',thr
         sc(max(0,f-1):min(stride-1,f+1),max(-NDJ,dj-1):min(NDJ,dj+1))=-1.e30
         j=ej(n)+dj
         do it=0,4
            t=(it+1)/2
            if(mod(it,2).eq.0) t=-t
            b=eb(n)+f+stride*t
            if(b.lt.0 .or. b.gt.nb0-1) cycle
            call system_clock(tick)
            if(real(tick-tick0)/real(trate).gt.tlim) return
            call fill_ll(im,b,j,ed(n),dens)
            call to_dens(dens,im)
            if(ldebug2) call genie(dens,-n,im)
            call try(dens,TAU,merge(20000,-2000,it.eq.0),noap,apval(:,:,1),bloc,ok1)
            iap=0
            if(.not.ok1) then                !The same, assuming the first callsign (CQ, MyCall)
               do ih=1,min(nap,2)
                  call try(dens,TAU-NAPBITS+1,5000,apn,apval(:,:,ih),bloc,ok1)
                  ok1=ok1 .and. aptype(bloc,ih)
                  if(ok1) exit
               enddo
               iap=1
            endif
            if(.not.ok1) cycle
            bits=bloc
            nd0=ndec
            call emit(iap,1,b,j,ed(n))
            if(ndec.gt.nd0) return           !(not the erased station itself, seen once more)
         enddo
      enddo
    end subroutine nnshadow

    subroutine sync_passes(is1)
! The drift passes of sync model is1 (drift_map: on the CPU, or recorded for the GPU with lgrec).
      integer, intent(in) :: is1
      do id=-ndr,ndr
         if(abs(id).gt.ndrfull) then
            if(lext) call drift_map(id,is1,jn1+mod(jn1,2),jn2,2)
! A large drift AND a clock seconds off (dub28; before, each was searched only with the other
! normal): every second drift outside the normal time range, at every fourth time step.
            if(lext .and. mod(id,2).eq.0 .and. .not.nojoint) then
               call drift_map(id,is1,0,jn1-1,4)
               call drift_map(id,is1,jn2+1+mod(jn2+1,2),j0max,4)   !(even steps only: the odd ones hold no maps there)
            endif
         else
            if(.not.lextnew) call drift_map(id,is1,jn1,jn2,1)
            if(lext) then
               call drift_map(id,is1,0,jn1-1,2)
               call drift_map(id,is1,jn2+1+mod(jn2+1,2),j0max,2)
            endif
         endif
      enddo
      if(lwx) then                          !(as the second stage above, in the QSO window)
         wlo(1)=b1
         whi(1)=b2
         do id=-ndr,ndr
            if(abs(id).gt.ndrfull) then
               call drift_map(id,is1,jn1+mod(jn1,2),jn2,2)
               if(mod(id,2).eq.0 .and. .not.nojoint) then
                  call drift_map(id,is1,0,jn1-1,4)
                  call drift_map(id,is1,jn2+1+mod(jn2+1,2),j0max,4)
               endif
            else
               call drift_map(id,is1,0,jn1-1,2)
               call drift_map(id,is1,jn2+1+mod(jn2+1,2),j0max,2)
            endif
         enddo
         wlo(1)=0
         whi(1)=nb0-1
      endif
    end subroutine sync_passes

    subroutine gpu_sync(is1,ok,chk)
! The drift passes of sync model is1 on the GPU.  ok: done (metr, idrr, metxr, idxr are set).
! chk (DUBX_GPU_CHECK=1): the GPU result is kept in gm/gi for gpu_compare, and the CPU does it.
!
! The time budget of dub2_rx is written in the time of the first maps (tsync1): what is held
! back for the second stage, when that stage may start and how long it may run.  With the
! GPU's own time, a third of the CPU's, the second stage had less time for its decodes than it
! has on the CPU.  So the budget gets the CPU's time, and that is measured, not estimated: the
! first map of the first round is computed by the CPU (tcal); the other one, of the same
! passes, goes to the GPU and counts as tcal - tgeq collects the difference, and tsync1 is the
! CPU's time again.  (Estimates from a part were tried: by the cells of one pass the budget saw
! 15-50% less than the CPU's time - most passes of the first round are the wide search in the
! QSO window, 322 of 339, which cost the start of their loops rather than their cells; with
! one loop of each kind timed, twice as much.  Too little takes time from the second stage,
! too much from the first round.)
! The first pass is computed by the CPU in every call, before the GPU gets them all.  Computed
! twice it changes nothing: a map enters the best over the drifts only where it is greater, and
! it is not greater than itself.  With it a video card that computes wrongly (driver, memory)
! shows: its result must be what the CPU had after that pass, or greater.  If it is not, the
! GPU is switched off for the rest of the process and the CPU computes this map.
! And where the CPU would finish the other passes in less than TGPUMIN (the few cells around an
! erased station in the later rounds), it does: the transfer to the GPU alone takes that long.
      integer, intent(in) :: is1
      logical, intent(out) :: ok,chk
      integer, allocatable :: dio(:,:),pio(:,:),drow(:),wsave(:,:)
      real dummyr(1),tcall,teq,ts,tmin,tenv
      integer dummyi(1),idd,k,rc,iv,ip,nwsave,nbad,istat
      integer(8) tk0,tk1,tk2,tk3
      real(8) c1,cells1,cells
      character(len=8) envg
      ok=.false.
      chk=.false.
      call system_clock(tk0)
      if(allocated(gpass)) deallocate(gpass)
      if(allocated(gwin)) deallocate(gwin)
      allocate(gpass(8,64),gwin(2,16))
      ngp=0
      ngw=0
      ngwl=0
      lgrec=.true.
      call sync_passes(is1)
      lgrec=.false.
      if(ngp.eq.0) then                        !(nothing to compute)
         ok=.true.
         return
      endif
! The first map of the first round: the CPU's, timed (not when the two are being compared)
      if(iround.eq.1 .and. tcal.lt.0. .and. dub_gpu_check().eq.0) then
         call system_clock(tk1)
         call sync_passes(is1)
         call system_clock(tk2)
         tcal=real(tk2-tk1)/real(trate)
         ncal=ngp
         ok=.true.
         if(ldebug2) write(0,'(a,i2,a,i3,a,i5,a,f7.4)') 'dub2 gpu sync',is1,' round',iround,' passes',ngp,  &
              ' on the cpu, for the budget:',tcal
         return
      endif
! Pass 1 on the CPU, in the windows it was recorded with
      nwsave=nwin
      allocate(wsave(2,max(1,nwsave)))
      wsave(1,1:nwsave)=wlo(1:nwsave)
      wsave(2,1:nwsave)=whi(1:nwsave)
      nwin=gpass(7,1)
      do iv=1,nwin
         wlo(iv)=gwin(1,gpass(6,1)+iv)
         whi(iv)=gwin(2,gpass(6,1)+iv)
      enddo
      call system_clock(tk1)
      call drift_map(gpass(1,1),is1,gpass(2,1),gpass(3,1),gpass(4,1))
      call system_clock(tk2)
      ts=real(tk2-tk1)/real(trate)
      cells=0.d0
      cells1=0.d0
      do ip=1,ngp
         c1=0.d0
         do iv=gpass(6,ip)+1,gpass(6,ip)+gpass(7,ip)
            c1=c1+max(0,gwin(2,iv)-gwin(1,iv)+1)
         enddo
         c1=c1*((gpass(3,ip)-gpass(2,ip))/gpass(4,ip)+1)
         if(ip.eq.1) cells1=c1
         cells=cells+c1
      enddo
      teq=0.
      if(cells1.gt.0.d0) teq=ts*real(cells/cells1)   !All passes on the CPU, by their cells
      if(iround.eq.1 .and. tcal.ge.0. .and. ngp.eq.ncal) teq=tcal   !(the same passes were timed)
      chk=dub_gpu_check().ne.0
      tmin=TGPUMIN
      call get_environment_variable('DUBX_GPU_TMIN',envg,status=istat)   !(tests: another limit, seconds)
      if(istat.eq.0) then
         read(envg,*,iostat=istat) tenv
         if(istat.eq.0) tmin=tenv
      endif
      if(teq-ts.lt.tmin .and. cells1.gt.0.d0 .and. .not.chk) then
         do ip=2,ngp                           !(the CPU goes on from the list: the same passes, in order)
            nwin=gpass(7,ip)
            do iv=1,nwin
               wlo(iv)=gwin(1,gpass(6,ip)+iv)
               whi(iv)=gwin(2,gpass(6,ip)+iv)
            enddo
            call drift_map(gpass(1,ip),is1,gpass(2,ip),gpass(3,ip),gpass(4,ip))
         enddo
         ok=.true.
         if(ldebug2) write(0,'(a,i2,a,i3,a,i5,a,f7.4)') 'dub2 gpu sync',is1,' round',iround,' passes',ngp,  &
              ' left to the cpu, which takes',teq
      endif
      nwin=nwsave
      wlo(1:nwsave)=wsave(1,1:nwsave)
      whi(1:nwsave)=wsave(2,1:nwsave)
      if(ok) return
      chk=.false.
      allocate(dio(ndat,-ndr:ndr),pio(max(1,npil),-ndr:ndr),drow(ndat))
      do idd=-ndr,ndr
         do k=1,ndat
            dio(k,idd)=ioffs(idata(k),idd)
         enddo
         do k=1,npil
            pio(k,idd)=stride*ptone(k,nvar) + ioffs(ipilot(k,nvar),idd)
         enddo
      enddo
      do k=1,ndat
         drow(k)=NSTEP*(idata(k)-1)
      enddo
      if(allocated(gm)) then
         if(any(shape(gm).ne.[nb0,j0max+1])) deallocate(gm,gi,gx,gxi)
      endif
      if(.not.allocated(gm)) allocate(gm(0:nb0-1,0:j0max),gi(0:nb0-1,0:j0max),gx(0:nb0-1,0:j0max),gxi(0:nb0-1,0:j0max))
      gm=metr(:,:,is1)
      gi=idrr(:,:,is1)
      if(allocated(metxr)) then
         gx=metxr(:,:,is1)
         gxi=idxr(:,:,is1)
         rc=dub_gpu_sync_maps(nb0,nb,nfr,j0max+1,ndr,ndat,npil,DRPEN,logw,cp,dio,pio,drow,  &
              ngp,gpass,ngw,gwin,gm,gi,gx,gxi)
      else
         rc=dub_gpu_sync_maps(nb0,nb,nfr,j0max+1,ndr,ndat,npil,DRPEN,logw,cp,dio,pio,drow,  &
              ngp,gpass,ngw,gwin,gm,gi,dummyr,dummyi)
      endif
      if(rc.ne.0) return                       !(the CPU does it; dub_gpu.c has switched the GPU off)
      call get_environment_variable('DUBX_GPU_FAULT',envg,status=istat)   !(tests: a wrong cell, as a broken card would give)
      if(istat.eq.0) gm(gwin(1,gpass(6,1)+1),gpass(2,1))=-2.e30
! Every cell: as the CPU left it after pass 1, or greater
      nbad=count(.not.((gm.eq.metr(:,:,is1) .and. gi.eq.idrr(:,:,is1)) .or. gm.gt.metr(:,:,is1)))
      if(allocated(metxr)) nbad=nbad + count(.not.((gx.eq.metxr(:,:,is1) .and. gxi.eq.idxr(:,:,is1))  &
           .or. gx.gt.metxr(:,:,is1)))
      if(nbad.gt.0) then
         write(0,'(a,i9,a)') 'dubxgpu: the video card got',nbad,' cells of a sync map wrong'
         call dub_gpu_fail()
         return                                !(the CPU computes this map, and all from now on)
      endif
      if(dub_gpu_check().ne.0) then
         chk=.true.
         return
      endif
      metr(:,:,is1)=gm
      idrr(:,:,is1)=gi
      if(allocated(metxr)) then
         metxr(:,:,is1)=gx
         idxr(:,:,is1)=gxi
      endif
      ok=.true.
      call system_clock(tk3)
      tcall=real(tk3-tk0)/real(trate)
      if(teq.gt.tcall) tgeq=tgeq+(teq-tcall)
      if(ldebug2) write(0,'(a,i2,a,i3,a,i5,a,f7.4,a,f7.4)') 'dub2 gpu sync',is1,' round',iround,' passes',ngp,  &
           ' took',tcall,' the cpu would take',teq
    end subroutine gpu_sync

    subroutine gpu_compare(is1)
! DUBX_GPU_CHECK=1: the GPU's maps against the CPU's, bit for bit.
      integer, intent(in) :: is1
      integer nbad,nbadx
      nbad=count(transfer(gm,1,size(gm)).ne.transfer(metr(:,:,is1),1,size(gm))  &
           .or. transfer(gi,1,size(gi)).ne.transfer(idrr(:,:,is1),1,size(gi)))
      nbadx=0
      if(allocated(metxr)) nbadx=count(transfer(gx,1,size(gx)).ne.transfer(metxr(:,:,is1),1,size(gx))  &
           .or. transfer(gxi,1,size(gxi)).ne.transfer(idxr(:,:,is1),1,size(gxi)))
      write(0,'(a,i2,a,i3,a,i5,a,i9,a,i9,a,i9)') 'dubxgpu check sync',is1,' round',iround,' passes',ngp,  &
           ' cells',size(gm),' differ',nbad,' wide differ',nbadx
    end subroutine gpu_compare

    subroutine grec(id,is1,j1,j2,js)
! drift_map with lgrec: the pass is written down for the GPU (with the windows it covers).
      integer, intent(in) :: id,is1,j1,j2,js
      integer, allocatable :: t(:,:)
      integer iv
      logical same
      same=ngwl.eq.nwin .and. ngw.gt.0
      if(same) then
         do iv=1,nwin
            if(gwin(1,ngw-nwin+iv).ne.wlo(iv) .or. gwin(2,ngw-nwin+iv).ne.whi(iv)) same=.false.
         enddo
      endif
      if(.not.same) then
         if(ngw+nwin.gt.size(gwin,2)) then
            allocate(t(2,2*(ngw+nwin)))
            t(:,1:ngw)=gwin(:,1:ngw)
            call move_alloc(t,gwin)
         endif
         do iv=1,nwin
            gwin(1,ngw+iv)=wlo(iv)
            gwin(2,ngw+iv)=whi(iv)
         enddo
         ngw=ngw+nwin
         ngwl=nwin
      endif
      if(ngp.ge.size(gpass,2)) then
         allocate(t(8,2*size(gpass,2)))
         t(:,1:ngp)=gpass(:,1:ngp)
         call move_alloc(t,gpass)
      endif
      ngp=ngp+1
      gpass(1,ngp)=id
      gpass(2,ngp)=j1
      gpass(3,ngp)=j2
      gpass(4,ngp)=js
      gpass(5,ngp)=merge(1,0,abs(id).gt.ndrfull)
      gpass(6,ngp)=ngw-nwin                    !(0-based: the first window of this pass)
      gpass(7,ngp)=nwin
      gpass(8,ngp)=0
    end subroutine grec

    subroutine drift_map(id,is1,j1,j2,js)
! Sync map of drift hypothesis id for start times j1..j2 (every js-th), merged into the best
! over the drifts: metr/idrr, or metxr/idxr for the wide drift range.
      integer, intent(in) :: id,is1,j1,j2,js
      integer iv,i1,i2
      if(j2.lt.j1) return
      if(lgrec) then
         call grec(id,is1,j1,j2,js)
         return
      endif
      jf1=j1
      jf2=j2
      jfs=js
      call frame_metric(id,metd)
      do iv=1,nwin
         i1=wlo(iv)
         i2=whi(iv)
! Most stations do not drift: a drifting alignment has to beat the steady one by DRPEN, or
! noise picks a wrong drift for a weak steady signal (the best of 17 is 0.2 dB of threshold).
         if(id.ne.0) metd(i1:i2,j1:j2:js)=metd(i1:i2,j1:j2:js)-DRPEN
         if(abs(id).gt.ndrfull) then
            where(metd(i1:i2,j1:j2:js).gt.metxr(i1:i2,j1:j2:js,is1))
               metxr(i1:i2,j1:j2:js,is1)=metd(i1:i2,j1:j2:js)
               idxr(i1:i2,j1:j2:js,is1)=id
            end where
         else
            where(metd(i1:i2,j1:j2:js).gt.metr(i1:i2,j1:j2:js,is1))
               metr(i1:i2,j1:j2:js,is1)=metd(i1:i2,j1:j2:js)
               idrr(i1:i2,j1:j2:js,is1)=id
            end where
         endif
      enddo
    end subroutine drift_map

    subroutine frame_metric(id,m)
! Log-likelihood ratio "a frame starts at time step j with tone 0 at bin b" for all
! (b,j): data symbols averaged over the tones, pilots in their own cells.
      integer, intent(in) :: id
      real, intent(out) :: m(0:nb0-1,0:j0max)
      integer j,k,io,lo,hi,i,iv
!$omp parallel do private(k,io,lo,hi,i,iv)
      do j=jf1,jf2,jfs
         do iv=1,nwin                        !(only the intervals of this round, see the round loop)
            m(wlo(iv):whi(iv),j)=0.
            do k=1,ndat
               io=ioffs(idata(k),id)
               lo=max(wlo(iv),-io)
               hi=min(whi(iv),nb0-1-io)
               m(lo:hi,j)=m(lo:hi,j) + logw(lo+io:hi+io,j+NSTEP*(idata(k)-1))
            enddo
            do k=1,npil
               i=stride*ptone(k,nvar) + ioffs(ipilot(k,nvar),id)
               lo=max(wlo(iv),-i)
               hi=min(whi(iv),nb-1-i)
! not clipped: with a very strong signal every nearby cell saturates the data term,
! and only the pilots still mark the true alignment
               m(lo:hi,j)=m(lo:hi,j) + cp(lo+i:hi+i,j,k)
            enddo
         enddo
      enddo
    end subroutine frame_metric

    subroutine genie(d,ic1,im1,lpk)
! Debugging aid: DUB2_GENIE holds a message; print what its codeword scores at this alignment
! (the decoder needs TAU), symbol by symbol.
      use packjt77, only: pack77
      real, intent(in) :: d(0:DUB2_Q-1,DUB2_NMAX)
      integer, intent(in) :: ic1,im1
      logical, intent(in), optional :: lpk
      character(len=37) :: gmsg
      character(len=77) :: g77
      integer gt(DUB2_NSYMMAX),k,i3,n3,ist
      real x(DUB2_NMAX)
      call get_environment_variable('DUB2_GENIE',gmsg,status=ist)
      if(ist.ne.0) return
      i3=-1
      n3=-1
      call pack77(gmsg,i3,n3,g77)
      call dub2_gen(g77,0,nvar,gt)
      do k=1,ndat
         x(k)=d(imap(gt(idata(k)),k,nf),k)
      enddo
      if(present(lpk)) then
         if(lpk) then
            x=0.
            do k=1,ndat/2
               x(k)=d(16*gt(idata(2*k-1))+gt(idata(2*k)),k)
            enddo
         endif
      endif
!$omp critical(dub2_genie)
      write(0,'(a,i3,a,i2,a,f7.1,a,50i3)') 'dub2 genie cand',ic1,' model',im1,' density',sum(x(1:ndat)),' :',nint(x(1:ndat))
      if(sum(x(1:ndat)).gt.90.0 .and. .not.present(lpk)) write(0,'(a,i3,a,i3,a,50i3)') 'dub2 genie top: right',  &
           count(x(1:ndat).ge.maxval(d(0:nq-1,1:ndat),1)-0.01),' of',ndat,' :',nint(maxval(d(0:nq-1,1:ndat),1))
!$omp end critical(dub2_genie)
    end subroutine genie

    subroutine fill_nn3(b0,j0,id,ll)
! The same from the frame network (dub2_nn3): it is given the nine cells around every tone of
! every symbol of the frame, pilots included, and returns all the log-likelihoods together.
      integer, intent(in) :: b0,j0,id
      real, intent(out) :: ll(0:DUB2_Q-1,DUB2_NMAX)
      real, allocatable :: a(:,:,:),lln(:,:)
      integer, parameter :: jt(6)=[-6,-4,-2,2,4,6]   !Cells 10-15: the same frequency, other moments
      integer i,t,k,j,io,jj
      allocate(a(DUB2_NN3_NC,0:nq-1,nsym),lln(0:nq-1,nsym))
      do i=1,nsym
         j=j0+NSTEP*(i-1)
         io=b0+ioffs(i,id)
         do t=0,nq-1
            do k=1,9
               a(k,t,i)=sqrt(max(s0(max(0,min(nb-1,io+stride*t+k-5)),j),0.0))
            enddo
            do k=10,DUB2_NN3_NC
               jj=j+jt(k-9)
               a(k,t,i)=1.0                    !(outside the recording: the noise level)
               if(jj.ge.0 .and. jj.le.nfr-1) a(k,t,i)=sqrt(max(s0(max(0,min(nb-1,io+stride*t)),jj),0.0))
            enddo
         enddo
      enddo
      if(nvar.eq.4) then
         call dub2_nnb_ll(a,npil,ipilot(1:npil,nvar),ptone(1:npil,nvar),lln)
      else if(nvar.eq.6) then
         call dub2_nn16_ll(a,npil,ipilot(1:npil,nvar),ptone(1:npil,nvar),lln)
      else
         call dub2_nn3_ll(a,npil,ipilot(1:npil,nvar),ptone(1:npil,nvar),lln)
      endif
      do k=1,ndat
         do t=0,nq-1
            ll(t,k)=lln(tmap(t,k,nf),idata(k))
         enddo
      enddo
    end subroutine fill_nn3

    subroutine fill_pairs(b0,j0,id,ll,llf,llg,llc,lc)
! DUB-HF.  A code symbol is two 16-tone symbols, and the transmitter's phase is continuous with
! the tones 1/Ts apart: at the start of every symbol the phase is that of the first plus
! 2 pi f0 Ts per symbol, whatever tones were sent.  So the complex amplitudes of the symbols add
! in phase for the tones that were sent, and the likelihood of a pair is that of a sum:
! twice the energy against one unknown phase, not two - and more with the symbols around it.
! An ideal decoder gains 1.1 dB by pairs and 1.5 dB by threes (dub-tools/bench/hfcap.py).
! Measured (dub33, 30 files): blind threshold -22.2 -> -23.9 dB.
!
! 1. The amplitudes are taken from the audio at the alignment of the candidate, refined: the sum
!    is lost with an error of a few milliseconds (the phase of tone t turns by 2 pi t dt/Ts), of
!    a tenth of a hertz, or of a step of the drift search (1.6 Hz over the frame: nothing to the
!    power of a tone, everything to its phase).  11 window positions 8 ms apart, each turned to
!    four positions 2 ms apart by the phases of its tones, 15 frequencies 0.12 Hz apart and three
!    drifts; scored on the four strongest tones of every symbol, pairs and fours of symbols.
! 2. That score is the largest of many sums of noise, and at -24.5 dB it picked a wrong
!    alignment in a quarter of the files.  So the NH best alignments (different in time or
!    drift) are kept, and each is judged by what it leads to: the likelihoods of its pairs give
!    the expected amplitude of every symbol, and the sum of those over the whole frame - with
!    the frequency and the drift now measured to a hundredth of a hertz - is large only when
!    the alignment is right.
! 3. For the alignment that wins: the likelihood of a pair summed over the NKPAIR strongest tones
!    of the symbol before it and after it (a pilot's tone is known), then twice with a phase
!    reference made of the expected amplitudes of the npairw symbols either side.
! ll(16a+b,k): information density in bits of the tones a, b in the data symbols 2k-1, 2k.
      integer, intent(in) :: b0,j0,id
      real, intent(out) :: ll(0:DUB2_Q-1,DUB2_NMAX)
      real, intent(out), optional :: llf(0:DUB2_Q-1,DUB2_NMAX),llg(0:DUB2_Q-1,DUB2_NMAX)   !In fading: with and without a reference
      real, intent(out), optional :: llc(0:DUB2_Q-1,DUB2_NMAX,2)   !Two stations in one place: by the phase of each
      logical, intent(out), optional :: lc   !... filled: the signal is strong enough
      real cq,sph(0:35),phi,kap
      integer nl1,iph,i2
      complex rot
      integer, parameter :: NZ=320               !Samples per symbol after the mixer
      integer, parameter :: NOF=11, NDF=15       !Timing and frequency hypotheses
      integer, parameter :: NH=24                !Alignments kept for the second look
      integer hid(NH)
      complex, allocatable :: z(:)
      complex :: ker(0:NZ-1,0:15),w,ph,cc(0:15,DUB2_NSYMMAX),cf(0:15,DUB2_NSYMMAX),ch(0:15,DUB2_NSYMMAX,NH)
      complex :: dn(0:15,DUB2_NSYMMAX),dw(0:15,DUB2_NSYMMAX),pv(NKPAIR),nx(NKPAIR),u,ramp(0:15)
      complex :: top(4,DUB2_NSYMMAX),e2(4,DUB2_NSYMMAX),ex(DUB2_NSYMMAX)
      real :: p(16*DUB2_NSYMMAX),f0,fc,fdot,tt,q,qh(NH),dfq(NH),ddq(NH),qloc,dfloc,sig,emax,cap,x,dfh,ddr
      real :: qc,qcbest,dfe,dde,pp(0:255),l2(0:DUB2_Q-1,DUB2_NMAX)
      integer ndec,m,n,k,t,io,jf,jd,jt,s0,i1,a,b,ka,kb,mg,ih,nh1,jj(1),it,npv,nnx,ip1,in1
      logical lused(0:15)
      real(8) :: twopi,dphi,acc
      twopi=8.d0*atan(1.d0)
      ndec=nsps/NZ
      mg=NZ/8
      allocate(z(-mg:nsym*NZ+mg-1))
      f0=(ia+b0)*df
      fc=f0+7.5*12000.0/nsps
      fdot=id*DSTEP*df/((nsym-1)*ts)
      s0=(j0-npre)*hop                           !First sample of the frame (0-based)
      dphi=twopi*fc/12000.d0
      w=cmplx(cos(dphi),-sin(dphi))
      do m=-mg,nsym*NZ+mg-1
         i1=s0+m*ndec
         ph=cmplx(cos(dphi*i1),-sin(dphi*i1))
         z(m)=0.
         do k=1,ndec
            if(i1+k.ge.1 .and. i1+k.le.npts) z(m)=z(m)+iwave(i1+k)*ph
            ph=ph*w
         enddo
         tt=(m+0.5)*ndec/12000.0
         if(id.ne.0) z(m)=z(m)*cmplx(cos(0.5*twopi*fdot*tt*tt),-sin(0.5*twopi*fdot*tt*tt))
      enddo
      do t=0,15
         do m=0,NZ-1
            ker(m,t)=cmplx(cos(twopi*(t-7.5)*m/NZ),-sin(twopi*(t-7.5)*m/NZ))
         enddo
      enddo
! 1. The alignments
      nh1=0
      qh=-1.
      do io=1,NOF
         m=nint((io-(NOF+1)/2)*(2.0*mg)/(NOF-1))
         do n=1,nsym
            do t=0,15
               cc(t,n)=sum(z(m+(n-1)*NZ:m+n*NZ-1)*ker(:,t))
            enddo
            if(mod(n,2).eq.0) cc(:,n)=-cc(:,n)   !(the mixer is 7.5 tones above tone 0: half a turn per symbol)
         enddo
         do jt=0,3
            do t=0,15
               x=real(twopi)*(t-7.5)*(2.0*jt-3.0)/NZ
               ramp(t)=cmplx(cos(x),sin(x))
            enddo
            do n=1,nsym
               cf(:,n)=cc(:,n)*ramp
               lused=.false.
               do i1=1,4
                  jj=maxloc(real(cf(:,n))**2+aimag(cf(:,n))**2,mask=.not.lused)
                  lused(jj(1)-1)=.true.
                  top(i1,n)=cf(jj(1)-1,n)
               enddo
               do k=1,npil
                  if(ipilot(k,nvar).eq.n) top(:,n)=cf(ptone(k,nvar),n)
               enddo
            enddo
            do jd=-1,1
               ddr=jd*DSTEP*df/((nsym-1)*ts)     !Hz/s, about mid-frame
               qloc=-1.
               dfloc=0.
               do jf=1,NDF
                  dfh=(jf-(NDF+1)/2)*0.12*(15.0/ntrperiod)
                  x=0.
                  do n=1,nsym
                     e2(:,n)=top(:,n)*cmplx(cos(x),sin(x))
                     x=x-real(twopi)*(dfh+ddr*((n-0.5)*ts-0.5*nsym*ts))*ts
                  enddo
                  q=0.
                  do n=1,nsym-1                  !Every symbol with the next one, the four strongest tones
                     emax=0.
                     do a=1,4
                        emax=max(emax,maxval(real(e2(a,n)+e2(:,n+1))**2+aimag(e2(a,n)+e2(:,n+1))**2))
                     enddo
                     q=q+emax
                  enddo
                  do n=1,nsym-3                  !Four symbols, the two strongest tones: tells the frequencies apart
                     emax=0.
                     do a=1,2
                        do b=1,2
                           u=e2(a,n)+e2(b,n+1)
                           do i1=1,2
                              emax=max(emax,maxval(real(u+e2(i1,n+2)+e2(1:2,n+3))**2+aimag(u+e2(i1,n+2)+e2(1:2,n+3))**2))
                           enddo
                        enddo
                     enddo
                     q=q+emax
                  enddo
                  if(q.gt.qloc) then
                     qloc=q
                     dfloc=dfh
                  endif
               enddo
               if(nh1.lt.NH) then
                  nh1=nh1+1
                  ih=nh1
               else
                  jj=minloc(qh)
                  ih=jj(1)
                  if(qloc.le.qh(ih)) cycle
               endif
               qh(ih)=qloc
               hid(ih)=1000*io+10*jt+jd+1
               dfq(ih)=dfloc
               ddq(ih)=ddr
               ch(:,:,ih)=cf
            enddo
         enddo
      enddo
! 2. The one that leads to a carrier
      qcbest=-1.
      do ih=1,nh1
         call scale_rot(ch(:,:,ih),dfq(ih),ddq(ih),dw)
         do k=1,ndat/2
            ka=idata(2*k-1)
            kb=idata(2*k)
            do a=0,15
               do b=0,15
                  l2(16*a+b,k)=logi0(abs(dw(a,ka)+dw(b,kb)))
               enddo
            enddo
         enddo
         call expect(l2,dw,ex)
         call fine(ex,qc,dfe,dde)
         if(npairh.le.1) qc=qh(ih)              !(DUB2_PAIRH=1: the best score of step 1, a comparison)
         if(ldebug2) write(0,'(a,i6,a,f8.1,a,f6.2,a,f8.1,a,2f7.3)') 'dub2 pairs hyp',hid(ih),' score',qh(ih),' df',dfq(ih),' carrier',qc,' fine',dfe,dde
         if(qc.gt.qcbest) then
            qcbest=qc
            call scale_rot(ch(:,:,ih),dfq(ih)+dfe,ddq(ih)+dde,dn)
         endif
      enddo
! 3. The likelihoods
      do k=1,ndat/2
         ka=idata(2*k-1)
         kb=idata(2*k)
         call neighbours(ka-1,dn,pv,npv)
         call neighbours(kb+1,dn,nx,nnx)
         u=0.
         do n=ka+1,kb-1                          !(a pilot between the two: its tone is known)
            call neighbours(n,dn,nx,nnx)
            u=u+nx(1)
            call neighbours(kb+1,dn,nx,nnx)
         enddo
         do a=0,15
            do b=0,15
               acc=0.d0
               do ip1=1,npv
                  do in1=1,nnx
                     acc=acc+bi0(abs(pv(ip1)+dn(a,ka)+u+dn(b,kb)+nx(in1)))
                  enddo
               enddo
               ll(16*a+b,k)=real(log(acc))
            enddo
         enddo
      enddo
      do it=1,merge(2,0,npairw.gt.0)
         call expect(ll,dn,ex)
         do k=1,ndat/2
            ka=idata(2*k-1)
            kb=idata(2*k)
            u=sum(ex(max(1,ka-npairw):min(nsym,kb+npairw)))-ex(ka)-ex(kb)
            do a=0,15
               do b=0,15
                  l2(16*a+b,k)=logi0(abs(u+dn(a,ka)+dn(b,kb)))
               enddo
            enddo
         enddo
         ll(0:255,1:ndat/2)=l2(0:255,1:ndat/2)
      enddo
      do k=1,ndat/2
         ll(0:255,k)=ll(0:255,k)-minval(ll(0:255,k))   !(the reference lifts all of them alike)
         cap=max(2.0*LLCAP,0.22*maxval(ll(0:255,k)))
         where(ll(0:255,k).gt.cap) ll(0:255,k)=cap + 0.005*(ll(0:255,k)-cap)
         emax=maxval(ll(0:255,k))
         ll(0:255,k)=(ll(0:255,k) - emax - log(sum(exp(ll(0:255,k)-emax))/256.0))/LN2
      enddo
      if(.not.present(llf)) return
! 5. Two stations on one frequency that start together, to a millisecond (dub34).  Every symbol
!    then has two strong tones, and the sum of the tone of one station in a symbol and the tone
!    of the other in the next is as strong as the sum of two tones of one station: the pairs
!    cannot tell whose tone is whose, and the code would have to choose among 2^18 assignments.
!    The phase can: each station has one phase for the whole frame (dn is the frame with the
!    frequency and the drift taken out).  The two phases are the peaks of the sum over the
!    symbols of the largest projection of a tone on a direction; with a known phase the
!    likelihood of a tone is its projection, and the other station's tones lose by the cosine
!    of the angle between the two.  Only for a strong signal (cohmin times the noise amplitude).
      lc=.false.
      do iph=0,35
         phi=iph*real(twopi)/36.0
         rot=cmplx(cos(phi),-sin(phi))
         sph(iph)=0.
         do n=1,nsym
            sph(iph)=sph(iph)+maxval(real(dn(:,n)*rot))
         enddo
      enddo
      jj=maxloc(sph)
      iph=jj(1)-1
      if(sph(iph)/(nsym*2.0*sqrt(gpair)).ge.cohmin) then
         lc=.true.
         do i2=1,2
            if(i2.eq.2) then                     !The second: the best direction 40 degrees or more away
               do k=-3,3
                  sph(modulo(iph+k,36))=-1.e30
               enddo
               jj=maxloc(sph)
               iph=jj(1)-1
            endif
            phi=iph*real(twopi)/36.0
            rot=cmplx(cos(phi),-sin(phi))
            kap=max(sph(iph),0.)/(nsym*2.0*gpair)
            do k=1,ndat/2
               ka=idata(2*k-1)
               kb=idata(2*k)
               do a=0,15
                  do b=0,15
                     llc(16*a+b,k,i2)=kap*real((dn(a,ka)+dn(b,kb))*rot)
                  enddo
               enddo
               emax=maxval(llc(0:255,k,i2))
               llc(0:255,k,i2)=(llc(0:255,k,i2) - emax - log(sum(exp(llc(0:255,k,i2)-emax))/256.0))/LN2
            enddo
         enddo
      endif
! 4. In fading (dub34).  The level and the phase of the signal wander: a Doppler spread of 1 Hz
!    leaves them alike for a second, three symbols.  The whole-frame tests of step 2 mean nothing
!    then, and a likelihood that expects a steady level trusts the faded symbols too much.  So:
!    the alignment with the best score of step 1 (pairs and fours), the likelihood of a pair
!    whose gain is Rayleigh distributed - the power of the sum, not log I0 - and then twice with
!    the expected amplitudes of npairf-1 symbols either side as a phase reference.
!    (dub-tools/bench/fadeit.py: 94 bits at -21.0 dB with a spread of 1 Hz, symbol by symbol -19.8.)
      jj=maxloc(qh(1:nh1))
      call scale_rot(ch(:,:,jj(1)),dfq(jj(1)),ddq(jj(1)),dw)
      cq=gfade/(4.0*gpair)
      do k=1,ndat/2
         ka=idata(2*k-1)
         kb=idata(2*k)
         do a=0,15
            do b=0,15
               u=dw(a,ka)+dw(b,kb)
               llf(16*a+b,k)=cq*(real(u)**2+aimag(u)**2)/(1.0+2.0*gfade)
            enddo
         enddo
      enddo
      llg=llf
      call norm_pairs(llg)
      do it=1,merge(2,0,npairf.gt.1)
         call expect(llf,dw,ex)
         do k=1,ndat/2
            ka=idata(2*k-1)
            kb=idata(2*k)
            n=max(1,ka-npairf+1)
            nl1=min(nsym,kb+npairf-1)
            u=sum(ex(n:nl1))-ex(ka)-ex(kb)
            do a=0,15
               do b=0,15
                  w=u+dw(a,ka)+dw(b,kb)
                  l2(16*a+b,k)=cq*(real(w)**2+aimag(w)**2)/(1.0+(nl1-n+1)*gfade)
               enddo
            enddo
         enddo
         llf(0:255,1:ndat/2)=l2(0:255,1:ndat/2)
      enddo
      call norm_pairs(llf)
    end subroutine fill_pairs

    subroutine fill_coh(b0,j0,id,ll,nr,nrf,dnr,tl,ql,ta)
! Submode A (dub36): what fill_pairs does for DUB-HF, for 64 tones and one tone per code symbol.
! The transmitter's phase is continuous and the tones are 1/Ts apart, so the complex amplitudes
! of the tones that were sent add in phase over the frame; a symbol read against the symbols
! around it has a phase reference.  Symbol by symbol the limit of the frame is -27.6 dB (30 s),
! pairs -28.5, a known phase -29.8 (dub-tools/bench/acap.py).
! 1. The amplitudes from the audio at NP positions of the symbol window two samples of 320 apart
!    (the phase of tone t turns by 2 pi t dt/Ts: 64 tones want the time to a few thousandths of
!    a symbol), with the frame COH_NSH tones lower to COH_NSH tones higher than the candidate has it
!    (the search tells whole tones apart by the three pilots alone, and at -27.5 dB it is a
!    tone or three off in a third of the files), and for a candidate that drifts without its
!    drift too (a steady frame is found as a drifting one that crosses it).  At each the
!    expected amplitude of every symbol (its tones weighted by what they say one by one), and
!    the frequency and drift at which those add up best over the frame: every alignment is
!    judged by that sum.
! 2. The nr alignments with the strongest sums (positions next to a better one are not counted):
!    the caller decodes them in turn, the best is not always the right one.
! 3. The likelihoods: with the NKPAIR strongest tones of the symbol before and after (a pilot's
!    tone is known), then twice with the expected amplitudes of ncohw symbols either side.
! 4. In fading (Doppler spread: EME) the phase holds for a few symbols, not for the frame.  The
!    alignments are judged again by the sums of every symbol with the next, and the nrf best
!    are read with the likelihood of a signal whose gain is Rayleigh distributed - the power
!    of the sum of a symbol and the expected amplitudes of the ncohfw symbols either side.
!    dub-tools/bench/afade.py (30 s, the neighbours' tones known): a spread of 0.2 Hz -24.8 ->
!    -26.8 dB, 0.5 Hz -24.5 -> -26.2, 1 Hz -24.2 -> -24.9, 2 Hz nothing.
! ll(c,k,r): information density in bits of code symbol c in data symbol k, at the alignment of
! rank r; r = nr+1 .. nr+nrf: those of step 4.
      use packjt77, only: pack77
      integer, intent(in) :: b0,j0,id,nr,nrf
      real, intent(out) :: ll(0:63,DUB2_NMAX,*)
      complex, intent(out) :: dnr(0:63,nsym,*)        !The amplitudes at those alignments (coh_verify)
! With ta, the tones of the COH_NAK data symbols an a-priori first callsign fills: COH_NRA ranks
! more (after those of step 4), of the alignments judged with these tones known as the pilots'
! are - seven known symbols instead of three.  Apart from the others: with them the frame of a
! station that calls somebody else would be judged with four wrong tones.
      integer, intent(in), optional :: ta(COH_NAK)
      real, allocatable :: hqa(:,:)
      integer, allocatable :: hjda(:,:)
      integer irr,nra1
! With tl, the tones of an expected message: nothing of the above, but ql, how far in bits that
! message stands out of noise at its best alignment (no whole-tone shifts: the cell is where the
! message fits).  A steady signal: the power of the sum of its amplitudes over the frame, one
! exponential in noise, less the 2^16.3 alignments (44 positions x 2 drifts x 53 x 17).  Fading:
! the powers of the sums of four symbols, a gamma of nsym/4 in noise, less 2^8.8 (44 x 2 x 5).
      integer, intent(in), optional :: tl(nsym)
      real, intent(out), optional :: ql
      real gq,gs,gt1,gst,gfd
      integer nbl,ig
      integer NP,NHY
      integer, parameter :: NDR=8                !Drift steps either side, 1/16 of a step of the search
      integer, parameter :: NT=64
      complex, allocatable :: z(:,:),ker(:,:),cc(:,:),cf(:,:),dn(:,:),dw(:,:)
      real, allocatable :: lt(:,:),l2(:,:),wt(:,:)
      complex :: w,ph,pv(NKPAIR),nx(NKPAIR),u,ex(DUB2_NSYMMAX),exd(DUB2_NSYMMAX),rot
      integer, parameter :: NFB=20               !Coarse frequency steps either side (0.39 Hz at 30 s: a candidate one cell of the search off is 0.31 Hz away)
      real :: f0,fc,fdot,tt,q,qb,emax,cap,dfh,ddr,fstep,sig,p((NT+2*COH_NSH)*DUB2_NSYMMAX)
      real, allocatable :: hq(:,:),hqf(:),hdff(:)
      integer, allocatable :: hpos(:),hsh(:),hv(:),hjd(:,:)
      integer jj2(2),ib,nwl
      real ee(NKPAIR+1,NKPAIR+1)
      character(len=37) :: gmsg
      character(len=77) :: g77
      integer gt(DUB2_NSYMMAX),ist,i3,n3
      integer ndec,m,n,k,t,io,jf,jd,jt,s0,i1,a,mg,ip,jj(1),it,npv,nnx,ip1,in1,nfs,ir,iv,nv,is,nh,ih,idv
      real(8) :: twopi,dphi,acc
      twopi=8.d0*atan(1.d0)
      NP=4*ckm*COH_NOF
      NHY=2*NP*(2*COH_NSH+1)
      allocate(hq(-NFB:NFB,NHY),hqf(NHY),hdff(NHY),hpos(NHY),hsh(NHY),hv(NHY),hjd(-NFB:NFB,NHY))
      ist=1
      if(ldebug2) call get_environment_variable('DUB2_GENIE',gmsg,status=ist)
      if(ist.eq.0) then
         i3=-1
         n3=-1
         call pack77(gmsg,i3,n3,g77)
         call dub2_gen(g77,0,nvar,gt)
      endif
      ndec=nsps/(COH_NZ*ckm)
      mg=(COH_NZ/8)*ckm
      nv=merge(2,1,id.ne.0)
      allocate(z(-mg:nsym*czs+mg-1,nv),ker(0:COH_NZ-1,-COH_NSH:NT-1+COH_NSH),cc(-COH_NSH:NT-1+COH_NSH,nsym),cf(-COH_NSH:NT-1+COH_NSH,nsym))
      allocate(dn(0:NT-1,nsym),dw(0:NT-1,nsym),lt(0:NT-1,nsym),l2(0:NT-1,nsym),wt(-COH_NSH:NT-1+COH_NSH,nsym))
      f0=(ia+b0)*df
      fc=f0+31.5*ckm*12000.0/nsps
      s0=(j0-npre)*hop                           !First sample of the frame (0-based)
      dphi=twopi*fc/12000.d0
      w=cmplx(cos(dphi),-sin(dphi))
      if(ckm.gt.1) call coh_zb(-1,1,fc,s0,id*DSTEP*df/((nsym-1)*ts),nv,ndec,mg,z)
      do m=-mg,merge(nsym*COH_NZ+mg-1,-mg-1,ckm.eq.1)
         i1=s0+m*ndec
         ph=cmplx(cos(dphi*i1),-sin(dphi*i1))
         u=0.
         do k=1,ndec
            if(i1+k.ge.1 .and. i1+k.le.npts) u=u+iwave(i1+k)*ph
            ph=ph*w
         enddo
         tt=(m+0.5)*ndec/12000.0
         fdot=id*DSTEP*df/((nsym-1)*ts)
         z(m,1)=u*cmplx(cos(0.5*twopi*fdot*tt*tt),-sin(0.5*twopi*fdot*tt*tt))
! (without the drift: about the middle of the frame, where the drifting candidate was found)
         if(nv.eq.2) z(m,2)=u*cmplx(cos(twopi*fdot*0.5*nsym*ts*tt),-sin(twopi*fdot*0.5*nsym*ts*tt))
      enddo
      do t=-COH_NSH,NT-1+COH_NSH
         do m=0,COH_NZ-1
            ker(m,t)=cmplx(cos(twopi*(t-31.5)*m/COH_NZ),-sin(twopi*(t-31.5)*m/COH_NZ))
            if(crat.ne.1.0) ker(m,t)=cmplx(cos(twopi*(t-31.5)*m*crat/COH_NZ),-sin(twopi*(t-31.5)*m*crat/COH_NZ))
         enddo
      enddo
! 1. The alignments
      gst=-1.e30
      gfd=-1.e30
      nra1=merge(COH_NRA,0,present(ta))
      if(nra1.gt.0) allocate(hqa(-NFB:NFB,NHY),hjda(-NFB:NFB,NHY))
      fstep=1.0/(4.0*nsym*ts)                    !(a quarter of a turn over the frame)
      nfs=2*NFB                                                  !(the search is a quarter of a tone fine: an eighth either way, and some)
      nh=0
      sig=-1.
      do iv=1,nv
         do io=1,COH_NOF
            if(io.eq.1) then
               call coh_amp(z(:,iv),ker,io,mg,cc)
            else
               call coh_slide(z(:,iv),ker,io,mg,cc)
            endif
            if(sig.lt.0.) then                   !Noise level: most amplitudes are noise; their median power is ln 2 of the mean
               p(1:size(cc))=reshape(real(cc)**2+aimag(cc)**2,[size(cc)])
               call pctile(p,size(cc),50,sig)
               sig=sqrt(max(sig,1.e-20)/log(2.0))
            endif
            do jt=0,cnt-1
               call coh_turn(cc,jt,cf)
               if(present(tl)) then
                  do n=1,nsym
                     ex(n)=cf(tl(n),n)/sig
                  enddo
                  do jd=-NDR,NDR
                     call coh_chirp(ex,jd,exd)
                     do jf=-nfs,nfs
                        gst=max(gst,coh_sum(exd,jf*fstep)/(nsym*LN2)-16.3-cohxb)
                     enddo
                  enddo
                  nbl=nsym/4
                  do jf=-2,2
                     x=real(twopi)*0.1*jf
                     w=cmplx(cos(x),-sin(x))
                     gq=0.
                     do n=1,4*nbl,4
                        u=ex(n)+w*(ex(n+1)+w*(ex(n+2)+w*ex(n+3)))
                        gq=gq+0.25*(real(u)**2+aimag(u)**2)
                     enddo
                     gs=1.                       !(the tail of a gamma of nbl: exp(-x) sum x^i/i!)
                     gt1=1.
                     do ig=1,nbl-1
                        gt1=gt1*gq/ig
                        gs=gs+gt1
                     enddo
                     gfd=max(gfd,(gq-log(gs))/LN2-8.8-cohxb)
                  enddo
                  cycle
               endif
               call coh_wt(cf,sig,wt)
               do is=-COH_NSH,COH_NSH
                  call coh_ex(cf,wt,is,ex)
                  nh=nh+1
                  hq(:,nh)=-1.
                  hpos(nh)=cnt*(io-1)+jt
                  hsh(nh)=is
                  hv(nh)=iv
! (in fading: every symbol with the next, the frequency to a tenth of a tone)
                  hqf(nh)=-1.
                  do jf=-2,2
                     x=real(twopi)*0.1*jf
                     w=cmplx(cos(x),-sin(x))
                     q=sum(real(ex(1:nsym-1)+ex(2:nsym)*w)**2+aimag(ex(1:nsym-1)+ex(2:nsym)*w)**2)
                     if(q.gt.hqf(nh)) then
                        hqf(nh)=q
                        hdff(nh)=0.1*jf/ts
                     endif
                  enddo
! (coarse: half a turn over the frame a step, an eighth of a drift step; the best drift of every frequency)
                  do jd=-NDR,NDR,2
                     call coh_chirp(ex,jd,exd)
                     do jf=-nfs,nfs,2
! (most stations do not drift: a drifting alignment has to beat the steady one, as in the search)
                        q=coh_sum(exd,jf*fstep)*(1.0-cohd*abs(jd)/real(NDR))
                        if(q.gt.hq(jf/2,nh)) then
                           hq(jf/2,nh)=q
                           hjd(jf/2,nh)=jd
                        endif
                     enddo
                  enddo
                  if(nra1.gt.0) then
                     hqa(:,nh)=-1.
! (the known symbols alone: the expected amplitudes of the others are mostly noise where this is
! needed, and with them the right alignment was not among the ranks at -28.5 dB)
                     do k=1,ndat
                        ex(idata(k))=0.
                     enddo
                     do k=1,COH_NAK
                        ex(idata(APK(k)))=cf(is+ta(k),idata(APK(k)))
                     enddo
                     do jd=-NDR,NDR,2
                        call coh_chirp(ex,jd,exd)
                        do jf=-nfs,nfs,2
                           q=coh_sum(exd,jf*fstep)*(1.0-cohd*abs(jd)/real(NDR))
                           if(q.gt.hqa(jf/2,nh)) then
                              hqa(jf/2,nh)=q
                              hjda(jf/2,nh)=jd
                           endif
                        enddo
                     enddo
                  endif
               enddo
            enddo
         enddo
      enddo
      if(present(tl)) then
         ql=max(gst,gfd)
         if(ldebug2) write(0,'(a,2i6,a,2f7.1,a,es10.3)') 'dub2 list cell',b0,j0,' steady, fading',gst,gfd,' sig',sig
         return
      endif
      do ir=1,nr+nra1
! 2. The one of rank ir, its frequency and drift made fine
         irr=ir
         if(ir.gt.nr) irr=ir+nrf
         if(ir.eq.nr+1) then
            hq=hqa
            hjd=hjda
         endif
         jj2=maxloc(hq(:,1:nh))
         ib=jj2(1)-NFB-1
         ih=jj2(2)
         call coh_amp(z(:,hv(ih)),ker,hpos(ih)/cnt+1,mg,cc)
         call coh_turn(cc,mod(hpos(ih),cnt),cf)
         call coh_wt(cf,sig,wt)
         call coh_ex(cf,wt,hsh(ih),ex)
         do k=1,merge(ndat,0,ir.gt.nr)
            ex(idata(k))=0.
         enddo
         do k=1,merge(COH_NAK,0,ir.gt.nr)
            ex(idata(APK(k)))=cf(hsh(ih)+ta(k),idata(APK(k)))
         enddo
         qb=-1.
         dfh=0.
         ddr=0.
         do jd=hjd(ib,ih)-1,hjd(ib,ih)+1
            call coh_chirp(ex,jd,exd)
            do jf=2*ib-1,2*ib+1
               q=coh_sum(exd,jf*fstep)
               if(q.gt.qb) then
                  qb=q
                  dfh=jf*fstep
                  ddr=0.0625*jd*DSTEP*df/((nsym-1)*ts)
               endif
            enddo
         enddo
         if(ldebug2) write(0,'(a,i2,a,i3,a,i3,a,i2,a,f9.1,a,f7.3,a,f8.4)') 'dub2 coh rank',ir,' pos',hpos(ih),' tone',hsh(ih),  &
              ' variant',hv(ih),' carrier',sqrt(qb),' df',dfh,' drift',ddr
         call rot_coh(cf(hsh(ih):hsh(ih)+NT-1,:),sig,dfh,ddr,dn)
         dnr(:,:,irr)=dn
         if(ist.eq.0) write(0,'(a,i2,a,3f7.1)') 'dub2 coh verify rank',ir,' true word, +-4 +-8 all:',coh_verify(dn,gt,4,.false.),coh_verify(dn,gt,8,.false.),coh_verify(dn,gt,nsym,.false.)
! (the same place is not taken again; the same place a tone or more off scores nearly as much -
! only the pilots differ - and would take every rank: it is put back, not out)
         do k=1,nh
            if(hv(k).ne.hv(ih) .or. abs(hpos(k)-hpos(ih)).gt.2) cycle
            if(hsh(k).eq.hsh(ih)) then
               hq(max(-NFB,ib-1):min(NFB,ib+1),k)=-1.
            else
               hq(max(-NFB,ib-1):min(NFB,ib+1),k)=0.5*hq(max(-NFB,ib-1):min(NFB,ib+1),k)
            endif
         enddo
! 3. The likelihoods
! (with the a-priori callsign: the phase of the frame is that of its seven known symbols, and a
! tone is read against it as one of known phase is.  No symbol is its own or a neighbour's
! reference, so a wrong tone is not made as certain as a right one, as below - the search for
! a word did not end on those.  The ranks of step 2 get this reading too, nr+nrf+nra1 further.)
         if(present(ta)) then
            u=0.
            do k=1,npil
               u=u+dn(ptone(k,nvar),ipilot(k,nvar))
            enddo
            do k=1,COH_NAK
               u=u+dn(ta(k),idata(APK(k)))
            enddo
            q=max(abs(u),1.e-20)
! (dn is 2 sqrt(gcoh) times the amplitude in units of noise: rot_coh)
            lt=apg*real(dn*conjg(u))/(2.0*(npil+COH_NAK)*gcoh)
            call coh_bits(lt,ll(:,:,merge(irr,nr+nrf+nra1+ir,ir.gt.nr)))
            if(ir.gt.nr) cycle
         endif
         if(ncohs.eq.1) lt=logi0(abs(dn))
         do n=1,merge(0,nsym,ncohs.eq.1)
            call near_coh(n-1,dn,pv,npv)
            call near_coh(n+1,dn,nx,nnx)
            do a=0,NT-1
               acc=0.d0
               do ip1=1,npv
                  do in1=1,nnx
                     acc=acc+bi0(abs(pv(ip1)+dn(a,n)+nx(in1)))
                  enddo
               enddo
               lt(a,n)=real(log(acc))
            enddo
         enddo
         do it=1,merge(ncohi+ncohs,0,ncohw.gt.0)
            call expect_coh(lt,dn,ex)
            do n=1,nsym
               u=sum(ex(max(1,n-ncohw):min(nsym,n+ncohw)))-ex(n)
               l2(:,n)=logi0(abs(u+dn(:,n)))
            enddo
            lt=l2
         enddo
         do k=1,ndat
            n=idata(k)
            do t=0,nq-1
               ll(t,k,irr)=cohk*lt(tmap(t,k,nf),n)
            enddo
            ll(:,k,irr)=ll(:,k,irr)-minval(ll(:,k,irr))   !(the reference lifts all of them alike)
            cap=max(LLCAP,0.22*maxval(ll(:,k,irr)))
            where(ll(:,k,irr).gt.cap) ll(:,k,irr)=cap + 0.005*(ll(:,k,irr)-cap)
            emax=maxval(ll(:,k,irr))
            ll(:,k,irr)=(ll(:,k,irr) - emax - log(sum(exp(ll(:,k,irr)-emax))/nq))/LN2
         enddo
      enddo

! 4. In fading
      do ir=nr+1,nr+nrf
         jj=maxloc(hqf(1:nh))
         ih=jj(1)
         call coh_amp(z(:,hv(ih)),ker,hpos(ih)/cnt+1,mg,cc)
         call coh_turn(cc,mod(hpos(ih),cnt),cf)
         call rot_coh(cf(hsh(ih):hsh(ih)+NT-1,:),sig,hdff(ih),0.,dn)
         dnr(:,:,ir)=dn
         if(ist.eq.0) write(0,'(a,i2,a,3f7.1)') 'dub2 coh verify fading rank',ir-nr,' true word, +-1 +-2 +-3:',coh_verify(dn,gt,1,.true.),coh_verify(dn,gt,2,.true.),coh_verify(dn,gt,3,.true.)
         if(ldebug2) write(0,'(a,i2,a,i3,a,i3,a,i2,a,f9.1,a,f7.3)') 'dub2 coh fading rank',ir-nr,' pos',hpos(ih),' tone',hsh(ih),  &
              ' variant',hv(ih),' pairs',sqrt(hqf(ih)),' df',hdff(ih)
         do k=1,nh
            if(hv(k).ne.hv(ih) .or. abs(hpos(k)-hpos(ih)).gt.2) cycle
            hqf(k)=merge(-1.,0.5*hqf(k),hsh(k).eq.hsh(ih))
         enddo
         lt=(real(dn)**2+aimag(dn)**2)/(4.0*(1.0+gcoh))
! (the symbol with the one before and the one after, summed over the tones those may have had:
! their NKPAIR strongest, and "none of these" for the other tones - a pilot's tone is known)
         do n=1,merge(nsym,0,ncohfm.eq.1)
            call near_coh(n-1,dn,pv,npv)
            call near_coh(n+1,dn,nx,nnx)
            nwl=1+merge(1,0,n.gt.1)+merge(1,0,n.lt.nsym)
            do a=0,NT-1
               emax=-1.e30
               do ip1=1,npv+merge(1,0,npv.gt.1)
                  do in1=1,nnx+merge(1,0,nnx.gt.1)
                     u=dn(a,n)
                     if(ip1.le.npv) u=u+pv(ip1)
                     if(in1.le.nnx) u=u+nx(in1)
                     ee(ip1,in1)=(real(u)**2+aimag(u)**2)/(4.0*(1.0+nwl*gcoh))
                     if(ip1.gt.npv) ee(ip1,in1)=ee(ip1,in1)+log(real(NT-NKPAIR))
                     if(in1.gt.nnx) ee(ip1,in1)=ee(ip1,in1)+log(real(NT-NKPAIR))
                     emax=max(emax,ee(ip1,in1))
                  enddo
               enddo
               l2(a,n)=emax+log(sum(exp(ee(1:npv+merge(1,0,npv.gt.1),1:nnx+merge(1,0,nnx.gt.1))-emax)))
            enddo
         enddo
         if(ncohfm.eq.1) lt=l2
         do it=1,merge(ncohfi,ncohi+1,ncohfm.eq.1)
            call expect_coh(lt,dn,ex)
            do n=1,nsym
               nwl=min(nsym,n+ncohfw)-max(1,n-ncohfw)+1
               u=sum(ex(max(1,n-ncohfw):min(nsym,n+ncohfw)))-ex(n)
               l2(:,n)=(real(u+dn(:,n))**2+aimag(u+dn(:,n))**2)/(4.0*(1.0+nwl*gcoh))
            enddo
            lt=l2
         enddo
         do k=1,ndat
            n=idata(k)
            do t=0,nq-1
               ll(t,k,ir)=lt(tmap(t,k,nf),n)
            enddo
            ll(:,k,ir)=ll(:,k,ir)-minval(ll(:,k,ir))
            cap=max(LLCAP,0.05*maxval(ll(:,k,ir)))    !(goes as the power: see to_dens)
            where(ll(:,k,ir).gt.cap) ll(:,k,ir)=cap + 0.005*(ll(:,k,ir)-cap)
            emax=maxval(ll(:,k,ir))
            ll(:,k,ir)=(ll(:,k,ir) - emax - log(sum(exp(ll(:,k,ir)-emax))/nq))/LN2
         enddo
      enddo
    end subroutine fill_coh

    subroutine fill_coh_avg(is1,b0,j0,id,ll,nr,dnr)
! fill_coh for the mean of the last deep_k periods (deep_pass): the same frame in each of them,
! with a phase, a small frequency error and a drift of its own.  Their audio is kept (deep%w).
! - what a tone says by itself is the product over the periods of what it says in each;
! - an alignment (timing, whole tones) is judged by the sum over the periods of the powers of
!   the frame's coherent sum, each period at its best frequency and drift;
! - a symbol is read in every period against its neighbours of that period, whose tones are
!   weighted by what all the periods say together; the log likelihoods of the periods add.
! Steady ranks only.  dnr: the amplitudes of the newest period.
      integer, intent(in) :: is1,b0,j0,id,nr
      real, intent(out) :: ll(0:63,DUB2_NMAX,*)
      complex, intent(out) :: dnr(0:63,nsym,*)
      integer, parameter :: NDR=8, NT=64, NFB=20
      integer NP,NHY
      complex, allocatable :: z(:,:,:),ker(:,:),cc(:,:,:),cf(:,:,:),dn(:,:,:)
      real, allocatable :: lt(:,:),l2(:,:),wt(:,:),p(:)
      complex :: w,ph,u,ex(DUB2_NSYMMAX),exd(DUB2_NSYMMAX)
      real :: f0,fc,fdot,tt,q,qb,fstep,sig(NDEEPMAX),dfh,ddr,emax,cap
      real, allocatable :: hq(:)
      integer, allocatable :: hpos(:),hsh(:),hv(:),hjf(:,:),hjd(:,:)
      integer ndec,m,n,k,t,io,jf,jd,jt,s0,i1,mg,it,nfs,ir,iv,nv,is,nh,ih,kp,np1,jj(1)
      real(8) :: twopi,dphi
      twopi=8.d0*atan(1.d0)
      NP=4*ckm*COH_NOF
      NHY=2*NP*(2*COH_NSH+1)
      allocate(hq(NHY),hpos(NHY),hsh(NHY),hv(NHY),hjf(NDEEPMAX,NHY),hjd(NDEEPMAX,NHY))
      np1=deep_k
      ndec=nsps/(COH_NZ*ckm)
      mg=(COH_NZ/8)*ckm
      nv=merge(2,1,id.ne.0)
      allocate(z(-mg:nsym*czs+mg-1,nv,np1),ker(0:COH_NZ-1,-COH_NSH:NT-1+COH_NSH))
      allocate(cc(-COH_NSH:NT-1+COH_NSH,nsym,np1),cf(-COH_NSH:NT-1+COH_NSH,nsym,np1))
      allocate(dn(0:NT-1,nsym,np1),lt(0:NT-1,nsym),l2(0:NT-1,nsym),wt(-COH_NSH:NT-1+COH_NSH,nsym),p((NT+2*COH_NSH)*nsym))
      s0=(j0-npre)*hop
      fdot=id*DSTEP*df/((nsym-1)*ts)
      do kp=1,np1
         f0=(ia+b0+deep_sh(kp))*df
         fc=f0+31.5*ckm*12000.0/nsps
         dphi=twopi*fc/12000.d0
         w=cmplx(cos(dphi),-sin(dphi))
         if(ckm.gt.1) call coh_zb(is1,kp,fc,s0,fdot,nv,ndec,mg,z(:,:,kp))
         do m=-mg,merge(nsym*COH_NZ+mg-1,-mg-1,ckm.eq.1)
            i1=s0+m*ndec
            ph=cmplx(cos(dphi*i1),-sin(dphi*i1))
            u=0.
            do k=1,ndec
               if(i1+k.ge.1 .and. i1+k.le.npts) u=u+deep(is1)%w(i1+k,kp)*ph
               ph=ph*w
            enddo
            tt=(m+0.5)*ndec/12000.0
            z(m,1,kp)=u*cmplx(cos(0.5*twopi*fdot*tt*tt),-sin(0.5*twopi*fdot*tt*tt))
            if(nv.eq.2) z(m,2,kp)=u*cmplx(cos(twopi*fdot*0.5*nsym*ts*tt),-sin(twopi*fdot*0.5*nsym*ts*tt))
         enddo
      enddo
      do t=-COH_NSH,NT-1+COH_NSH
         do m=0,COH_NZ-1
            ker(m,t)=cmplx(cos(twopi*(t-31.5)*m/COH_NZ),-sin(twopi*(t-31.5)*m/COH_NZ))
            if(crat.ne.1.0) ker(m,t)=cmplx(cos(twopi*(t-31.5)*m*crat/COH_NZ),-sin(twopi*(t-31.5)*m*crat/COH_NZ))
         enddo
      enddo
! 1. The alignments
      fstep=1.0/(4.0*nsym*ts)
      nfs=2*NFB
      nh=0
      sig=-1.
      do iv=1,nv
         do io=1,COH_NOF
            do kp=1,np1
               if(io.eq.1) then
                  call coh_amp(z(:,iv,kp),ker,io,mg,cc(:,:,kp))
               else
                  call coh_slide(z(:,iv,kp),ker,io,mg,cc(:,:,kp))
               endif
               if(sig(kp).lt.0.) then
                  p=reshape(real(cc(:,:,kp))**2+aimag(cc(:,:,kp))**2,[size(p)])
                  call pctile(p,size(p),50,sig(kp))
                  sig(kp)=sqrt(max(sig(kp),1.e-20)/log(2.0))
               endif
            enddo
            do jt=0,cnt-1
! (cf of every period at this turn of cc, and wt: what every tone of every symbol says in all of them together)
               wt=0.
               do kp=1,np1
                  call coh_turn(cc(:,:,kp),jt,cf(:,:,kp))
                  wt=wt+logi0(abs(cf(:,:,kp))*(2.0*sqrt(gcoh)/sig(kp)))
               enddo
               do n=1,nsym
                  wt(:,n)=exp(wt(:,n)-maxval(wt(:,n)))
               enddo
               do is=-COH_NSH,COH_NSH
                  nh=nh+1
                  hq(nh)=0.
                  hpos(nh)=cnt*(io-1)+jt
                  hsh(nh)=is
                  hv(nh)=iv
                  do kp=1,np1
                     call coh_ex(cf(:,:,kp),wt,is,ex)
                     ex=ex/sig(kp)
                     qb=-1.
                     hjf(kp,nh)=0
                     hjd(kp,nh)=0
                     do jd=-NDR,NDR,2
                        call coh_chirp(ex,jd,exd)
                        do jf=-nfs,nfs,2
                           q=coh_sum(exd,jf*fstep)*(1.0-cohd*abs(jd)/real(NDR))
                           if(q.gt.qb) then
                              qb=q
                              hjf(kp,nh)=jf
                              hjd(kp,nh)=jd
                           endif
                        enddo
                     enddo
                     hq(nh)=hq(nh)+qb
                  enddo
               enddo
            enddo
         enddo
      enddo
      do ir=1,nr
! 2. The one of rank ir; the frequency and drift of every period made fine
         jj=maxloc(hq(1:nh))
         ih=jj(1)
         do kp=1,np1
            call coh_amp(z(:,hv(ih),kp),ker,hpos(ih)/cnt+1,mg,cc(:,:,kp))
         enddo
! (cf of every period at this turn of cc, and wt: what every tone of every symbol says in all of them together)
         wt=0.
         do kp=1,np1
            call coh_turn(cc(:,:,kp),mod(hpos(ih),cnt),cf(:,:,kp))
            wt=wt+logi0(abs(cf(:,:,kp))*(2.0*sqrt(gcoh)/sig(kp)))
         enddo
         do n=1,nsym
            wt(:,n)=exp(wt(:,n)-maxval(wt(:,n)))
         enddo
         do kp=1,np1
            call coh_ex(cf(:,:,kp),wt,hsh(ih),ex)
            qb=-1.
            dfh=0.
            ddr=0.
            do jd=hjd(kp,ih)-1,hjd(kp,ih)+1
               call coh_chirp(ex,jd,exd)
               do jf=hjf(kp,ih)-1,hjf(kp,ih)+1
                  q=coh_sum(exd,jf*fstep)
                  if(q.gt.qb) then
                     qb=q
                     dfh=jf*fstep
                     ddr=0.0625*jd*DSTEP*df/((nsym-1)*ts)
                  endif
               enddo
            enddo
            call rot_coh(cf(hsh(ih):hsh(ih)+NT-1,:,kp),sig(kp),dfh,ddr,dn(:,:,kp))
         enddo
         if(ldebug2) write(0,'(a,i2,a,i3,a,i3,a,i2,a,f9.1,a,i2)') 'dub2 coh avg rank',ir,' pos',hpos(ih),' tone',hsh(ih),  &
              ' variant',hv(ih),' sum',sqrt(hq(ih)),' periods',np1
         dnr(:,:,ir)=dn(:,:,1)
         do k=1,nh
            if(hv(k).ne.hv(ih) .or. abs(hpos(k)-hpos(ih)).gt.2) cycle
            hq(k)=merge(-1.,0.5*hq(k),hsh(k).eq.hsh(ih))
         enddo
! 3. The likelihoods
         lt=0.
         do kp=1,np1
            lt=lt+logi0(abs(dn(:,:,kp)))
         enddo
         do it=1,merge(ncohi+1,0,ncohw.gt.0)
            l2=0.
            do kp=1,np1
               call expect_coh(lt,dn(:,:,kp),ex)
               do n=1,nsym
                  u=sum(ex(max(1,n-ncohw):min(nsym,n+ncohw)))-ex(n)
                  l2(:,n)=l2(:,n)+logi0(abs(u+dn(:,n,kp)))
               enddo
            enddo
            lt=l2
         enddo
         do k=1,ndat
            n=idata(k)
            do t=0,nq-1
               ll(t,k,ir)=cohk*lt(tmap(t,k,nf),n)
            enddo
            ll(:,k,ir)=ll(:,k,ir)-minval(ll(:,k,ir))
            cap=max(LLCAP,0.22*maxval(ll(:,k,ir)))
            where(ll(:,k,ir).gt.cap) ll(:,k,ir)=cap + 0.005*(ll(:,k,ir)-cap)
            emax=maxval(ll(:,k,ir))
            ll(:,k,ir)=(ll(:,k,ir) - emax - log(sum(exp(ll(:,k,ir)-emax))/nq))/LN2
         enddo
      enddo

    end subroutine fill_coh_avg

    subroutine coh_bits(lt,llk)
! Log likelihoods of the tones of every symbol -> information densities of the code symbols, bits
      real, intent(in) :: lt(0:63,nsym)
      real, intent(out) :: llk(0:63,DUB2_NMAX)
      integer k1,t1
      real e1
      do k1=1,ndat
         do t1=0,nq-1
            llk(t1,k1)=lt(tmap(t1,k1,nf),idata(k1))
         enddo
         e1=maxval(llk(0:nq-1,k1))
         llk(0:nq-1,k1)=(llk(0:nq-1,k1) - e1 - log(sum(exp(llk(0:nq-1,k1)-e1))/nq))/LN2
      enddo
    end subroutine coh_bits

    subroutine rot_coh(c,sig,dfh,ddr,d)
! Amplitudes c of the 64 tones of the symbols of a frame (noise level sig), with the frequency
! error dfh (Hz) and the drift error ddr (Hz/s, about mid-frame) taken out, in the units of the
! likelihood: log I0(|sum|).
      complex, intent(in) :: c(0:63,nsym)
      real, intent(in) :: sig,dfh,ddr
      complex, intent(out) :: d(0:63,nsym)
      real x,tt
      integer n
      do n=1,nsym
         tt=(n-1)*ts
         x=-8.0*atan(1.0)*(dfh*tt+0.5*ddr*(tt-0.5*nsym*ts)**2)
         d(:,n)=c(:,n)*cmplx(cos(x),sin(x))*(2.0*sqrt(gcoh)/sig)
      enddo
    end subroutine rot_coh

    subroutine coh_zb(is1,kp,fc,s0,fdot,nv1,ndec,mg,z1)
! Submode B: its tones are ckm symbol rates apart, so the wave a tone makes in the mixer's output
! repeats ckm times in a symbol, with the opposite sign each time (the mixer is ckm*31.5 symbol
! rates above tone 0).  The ckm parts of a symbol are added with these signs: what is left is the
! frame of A in a ckm-th of the time, and fill_coh reads it as it reads A.  Every symbol has its
! own czs samples of z here (COH_NZ and the margins either side).  is1 < 0: this period's audio;
! otherwise period kp of the stored set is1.
      integer, intent(in) :: is1,kp,s0,nv1,ndec,mg
      real, intent(in) :: fc,fdot
      complex, intent(out) :: z1(-mg:nsym*czs+mg-1,nv1)
      integer n1,i,q,k,a,seg,m
      real(8) dphi,pi2
      complex w,ph,u
      real tt
      pi2=8.d0*atan(1.d0)
      dphi=pi2*fc/12000.d0
      w=cmplx(cos(dphi),-sin(dphi))
      seg=nsps/ckm
      z1=0.
      do n1=1,nsym
         do i=-mg,COH_NZ+mg-1
            m=(n1-1)*czs+i
            do q=0,ckm-1
               a=s0+(n1-1)*nsps+i*ndec+q*seg
               ph=cmplx(cos(dphi*a),-sin(dphi*a))
               u=0.
               do k=1,ndec
                  if(a+k.ge.1 .and. a+k.le.npts) then
                     if(is1.lt.0) then
                        u=u+iwave(a+k)*ph
                     else
                        u=u+deep(is1)%w(a+k,kp)*ph
                     endif
                  endif
                  ph=ph*w
               enddo
               if(mod(q,2).eq.1) u=-u
               tt=(a-s0+0.5*ndec)/12000.0
               z1(m,1)=z1(m,1)+u*cmplx(cos(0.5*real(pi2)*fdot*tt*tt),-sin(0.5*real(pi2)*fdot*tt*tt))
               if(nv1.eq.2) z1(m,2)=z1(m,2)+u*cmplx(cos(real(pi2)*fdot*0.5*nsym*ts*tt),-sin(real(pi2)*fdot*0.5*nsym*ts*tt))
            enddo
         enddo
      enddo
    end subroutine coh_zb

    subroutine coh_amp(z1,ker,io1,mg,cc)
! cc: the amplitudes of the tones of every symbol, the windows at position io1
      integer, intent(in) :: io1,mg
      complex, intent(in) :: z1(-mg:nsym*czs+mg-1),ker(0:COH_NZ-1,-COH_NSH:63+COH_NSH)
      complex, intent(out) :: cc(-COH_NSH:63+COH_NSH,nsym)
      integer m1,n1,t1
      m1=nint((io1-(COH_NOF+1)/2)*(2.0*mg)/(COH_NOF-1))
      do n1=1,nsym
         do t1=-COH_NSH,63+COH_NSH
            cc(t1,n1)=sum(z1(m1+(n1-1)*czs:m1+(n1-1)*czs+COH_NZ-1)*ker(:,t1))
         enddo
! (the mixer is 31.5 tone spacings above tone 0: ckm half turns per symbol - an even ckm, A 30 and
! 60 s and B 120 s, none; 30A -27 dB 3 -> 8 of 12 with this)
         if(mod(n1,2).eq.0 .and. mod(ckm,2).eq.1) cc(:,n1)=-cc(:,n1)
      enddo
    end subroutine coh_amp

    subroutine coh_slide(z1,ker,io1,mg,cc)
! coh_amp, from the amplitudes cc of position io1-1: the windows move by eight samples, so the
! sum of each loses eight terms and gains eight (a tenth of the work of summing it again)
      integer, intent(in) :: io1,mg
      complex, intent(in) :: z1(-mg:nsym*czs+mg-1),ker(0:COH_NZ-1,-COH_NSH:63+COH_NSH)
      complex, intent(inout) :: cc(-COH_NSH:63+COH_NSH,nsym)
      integer, parameter :: NS=(2*(COH_NZ/8))/(COH_NOF-1)
      complex e8(-COH_NSH:63+COH_NSH),d(0:NS*ckm-1),dg(0:NS*ckm-1),g8(-COH_NSH:63+COH_NSH)
      integer m0,n1,t1,ns1
      real x1
      ns1=NS*ckm                                 !(submode B: the same step in time)
! (tones 40 or more symbol rates apart, B 300 s: the windows move by more than half of themselves)
      if(2*ns1.ge.COH_NZ) then
         call coh_amp(z1,ker,io1,mg,cc)
         return
      endif
      m0=nint((io1-1-(COH_NOF+1)/2)*(2.0*mg)/(COH_NOF-1))   !Where the windows were
      do t1=-COH_NSH,63+COH_NSH
         x1=8.0*atan(1.0)*(t1-31.5)*NS/COH_NZ
         if(ckm.gt.1) x1=8.0*atan(1.0)*(t1-31.5)*ns1*crat/COH_NZ
         e8(t1)=cmplx(cos(x1),sin(x1))
         x1=8.0*atan(1.0)*(t1-31.5)*crat
         g8(t1)=cmplx(cos(x1),-sin(x1))           !(what a sample COH_NZ later comes with, when it is not -1)
      enddo
      do n1=1,nsym
! (the tones are half-integer multiples of the symbol rate: a sample COH_NZ later comes with the opposite sign)
         if(crat.ne.1.0) then
            d(0:ns1-1)=z1(m0+(n1-1)*czs:m0+(n1-1)*czs+ns1-1)
            dg(0:ns1-1)=z1(m0+(n1-1)*czs+COH_NZ:m0+(n1-1)*czs+COH_NZ+ns1-1)
            if(mod(n1,2).eq.0 .and. mod(ckm,2).eq.1) then
               d(0:ns1-1)=-d(0:ns1-1)
               dg(0:ns1-1)=-dg(0:ns1-1)
            endif
            do t1=-COH_NSH,63+COH_NSH
               cc(t1,n1)=e8(t1)*(cc(t1,n1)-sum(d(0:ns1-1)*ker(0:ns1-1,t1))+g8(t1)*sum(dg(0:ns1-1)*ker(0:ns1-1,t1)))
            enddo
            cycle
         endif
         d(0:ns1-1)=z1(m0+(n1-1)*czs:m0+(n1-1)*czs+ns1-1)+z1(m0+(n1-1)*czs+COH_NZ:m0+(n1-1)*czs+COH_NZ+ns1-1)
         if(mod(n1,2).eq.0 .and. mod(ckm,2).eq.1) d(0:ns1-1)=-d(0:ns1-1)
         do t1=-COH_NSH,63+COH_NSH
            cc(t1,n1)=e8(t1)*(cc(t1,n1)-sum(d(0:ns1-1)*ker(0:ns1-1,t1)))
         enddo
      enddo
    end subroutine coh_slide

    real function coh_verify(dn,tn,nw,lfade)
! Information density in bits of the frame whose tones are tn(1:nsym), at the alignment of dn:
! every data symbol read against the nw symbols either side with their tones taken from tn
! (a steady signal, or lfade: a gain that is Rayleigh distributed).  What fill_coh could read
! if it knew the neighbours' tones - and a codeword says what they are.
      complex, intent(in) :: dn(0:63,nsym)
      integer, intent(in) :: tn(nsym),nw
      logical, intent(in) :: lfade
      complex u
      real l(0:63),emax
      integer k,n,m,nl1
      coh_verify=0.
      do k=1,ndat
         n=idata(k)
         u=0.
         nl1=1
         do m=max(1,n-nw),min(nsym,n+nw)
            if(m.eq.n) cycle
            u=u+dn(tn(m),m)
            nl1=nl1+1
         enddo
         if(lfade) then
            l=(real(u+dn(:,n))**2+aimag(u+dn(:,n))**2)/(4.0*(1.0+nl1*gcoh))
         else
            l=logi0(abs(u+dn(:,n)))
         endif
         emax=maxval(l)
         coh_verify=coh_verify+(l(tn(n))-emax-log(sum(exp(l-emax))/64.0))/LN2
      enddo
    end function coh_verify

    subroutine coh_wt(cf,sig,wt)
! What every tone of every symbol says by itself (its likelihood, the strongest of the symbol 1):
! once for all the tones - the frames a tone lower or higher share them
      complex, intent(in) :: cf(-COH_NSH:63+COH_NSH,nsym)
      real, intent(in) :: sig
      real, intent(out) :: wt(-COH_NSH:63+COH_NSH,nsym)
      integer n1
      do n1=1,nsym
         wt(:,n1)=logi0(abs(cf(:,n1))*(2.0*sqrt(gcoh)/sig))
         wt(:,n1)=exp(wt(:,n1)-maxval(wt(:,n1)))
      enddo
    end subroutine coh_wt

    subroutine coh_ex(cf,wt,is1,ex)
! Expected amplitude of every symbol of the frame whose tone 0 is tone is1 of cf; a pilot's tone is known
      complex, intent(in) :: cf(-COH_NSH:63+COH_NSH,nsym)
      real, intent(in) :: wt(-COH_NSH:63+COH_NSH,nsym)
      integer, intent(in) :: is1
      complex, intent(out) :: ex(DUB2_NSYMMAX)
      integer n1,k1
      do n1=1,nsym
         ex(n1)=sum(wt(is1:is1+63,n1)*cf(is1:is1+63,n1))/sum(wt(is1:is1+63,n1))
      enddo
      do k1=1,npil
         ex(ipilot(k1,nvar))=cf(is1+ptone(k1,nvar),ipilot(k1,nvar))
      enddo
    end subroutine coh_ex

    subroutine coh_chirp(ex,jd1,exd)
! ex with the drift of jd1 sixteenths of a step of the search taken out (about mid-frame)
      complex, intent(in) :: ex(DUB2_NSYMMAX)
      integer, intent(in) :: jd1
      complex, intent(out) :: exd(DUB2_NSYMMAX)
      real ddr1,tt1,x1
      integer n1
      ddr1=0.0625*jd1*DSTEP*df/((nsym-1)*ts)     !Hz/s
      do n1=1,nsym
         tt1=(n1-1)*ts
         x1=-8.0*atan(1.0)*0.5*ddr1*(tt1-0.5*nsym*ts)**2
         exd(n1)=ex(n1)*cmplx(cos(x1),sin(x1))
      enddo
    end subroutine coh_chirp

    real function coh_sum(exd,dfh1)
! Power of the sum of the symbols' amplitudes exd with the frequency error dfh1 (Hz) taken out
      complex, intent(in) :: exd(DUB2_NSYMMAX)
      real, intent(in) :: dfh1
      complex w1,rot1,u1
      real x1
      integer n1
      x1=8.0*atan(1.0)*dfh1*ts
      w1=cmplx(cos(x1),-sin(x1))
      rot1=1.
      u1=0.
      do n1=1,nsym
         u1=u1+exd(n1)*rot1
         rot1=rot1*w1
      enddo
      coh_sum=real(u1)**2+aimag(u1)**2
    end function coh_sum

    subroutine coh_turn(cc,jt1,cf)
! cf: cc with the windows moved by -3, -1, 1 or 3 samples (jt1 = 0..3; submode B: by -19 .. 19, jt1 = 0..19)
      complex, intent(in) :: cc(-COH_NSH:63+COH_NSH,nsym)
      integer, intent(in) :: jt1
      complex, intent(out) :: cf(-COH_NSH:63+COH_NSH,nsym)
      complex ramp(-COH_NSH:63+COH_NSH)
      integer n1,t1
      real x1
      do t1=-COH_NSH,63+COH_NSH
         x1=8.0*atan(1.0)*(t1-31.5)*(2.0*jt1-3.0)/COH_NZ
         if(ckm.gt.1) x1=8.0*atan(1.0)*(t1-31.5)*(2.0*jt1-(cnt-1))*crat/COH_NZ
         ramp(t1)=cmplx(cos(x1),sin(x1))
      enddo
      do n1=1,nsym
         cf(:,n1)=cc(:,n1)*ramp
      enddo
    end subroutine coh_turn

    subroutine expect_coh(l,d,ex)
! Expected amplitude of every symbol: its amplitudes weighted by the probabilities of its tones; a pilot's tone is known.
      real, intent(in) :: l(0:63,nsym)
      complex, intent(in) :: d(0:63,nsym)
      complex, intent(out) :: ex(DUB2_NSYMMAX)
      real pp(0:63)
      integer k,n
      ex=0.
      do n=1,nsym
         pp=exp(l(:,n)-maxval(l(:,n)))
         ex(n)=sum(pp*d(:,n))/sum(pp)
      enddo
      do k=1,npil
         ex(ipilot(k,nvar))=d(ptone(k,nvar),ipilot(k,nvar))
      enddo
    end subroutine expect_coh

    subroutine near_coh(n1,dn,v,nv)
! The amplitudes symbol n1 may have had: its pilot tone, or its NKPAIR strongest; none outside the frame.
      integer, intent(in) :: n1
      complex, intent(in) :: dn(0:63,nsym)
      complex, intent(out) :: v(NKPAIR)
      integer, intent(out) :: nv
      integer i,jj(1)
      logical lused(0:63)
      v=0.
      nv=1
      if(n1.lt.1 .or. n1.gt.nsym) return
      do i=1,npil
         if(ipilot(i,nvar).eq.n1) then
            v(1)=dn(ptone(i,nvar),n1)
            return
         endif
      enddo
      lused=.false.
      nv=NKPAIR
      do i=1,NKPAIR
         jj=maxloc(abs(dn(:,n1)),mask=.not.lused)
         lused(jj(1)-1)=.true.
         v(i)=dn(jj(1)-1,n1)
      enddo
    end subroutine near_coh

    subroutine norm_pairs(l)
! In place: likelihoods of pairs that go as the power -> information density in bits (see to_dens)
      real, intent(inout) :: l(0:DUB2_Q-1,DUB2_NMAX)
      real cap,emax
      integer k
      do k=1,ndat/2
         l(0:255,k)=l(0:255,k)-minval(l(0:255,k))
         cap=max(2.0*LLCAP,0.05*maxval(l(0:255,k)))
         where(l(0:255,k).gt.cap) l(0:255,k)=cap + 0.005*(l(0:255,k)-cap)
         emax=maxval(l(0:255,k))
         l(0:255,k)=(l(0:255,k) - emax - log(sum(exp(l(0:255,k)-emax))/256.0))/LN2
      enddo
    end subroutine norm_pairs

    subroutine scale_rot(c,dfh,ddr,d)
! Amplitudes c of the symbols of a frame, with the frequency error dfh (Hz) and the drift error
! ddr (Hz/s, about mid-frame) taken out, in the units of the likelihood: log I0(|sum|).
      complex, intent(in) :: c(0:15,DUB2_NSYMMAX)
      real, intent(in) :: dfh,ddr
      complex, intent(out) :: d(0:15,DUB2_NSYMMAX)
      real p(16*DUB2_NSYMMAX),sig,x,tt
      integer n,t,k
! Noise level: most of the 16 amplitudes of a symbol are noise; their median power is ln 2 of the mean
      k=0
      do n=1,nsym
         do t=0,15
            k=k+1
            p(k)=real(c(t,n))**2+aimag(c(t,n))**2
         enddo
      enddo
      call pctile(p,k,50,sig)
      sig=sqrt(max(sig,1.e-20)/log(2.0))
      do n=1,nsym
         tt=(n-1)*ts
         x=-8.0*atan(1.0)*(dfh*tt+0.5*ddr*(tt-0.5*nsym*ts)**2)
         d(:,n)=c(:,n)*cmplx(cos(x),sin(x))*(2.0*sqrt(gpair)/sig)
      enddo
    end subroutine scale_rot

    subroutine expect(l,d,ex)
! Expected amplitude of every symbol: its amplitudes weighted by the probabilities of its tones
! (from the likelihoods l of the pairs); a pilot's tone is known.
      real, intent(in) :: l(0:DUB2_Q-1,DUB2_NMAX)
      complex, intent(in) :: d(0:15,DUB2_NSYMMAX)
      complex, intent(out) :: ex(DUB2_NSYMMAX)
      real pp(0:255)
      integer k,a
      ex=0.
      do k=1,npil
         ex(ipilot(k,nvar))=d(ptone(k,nvar),ipilot(k,nvar))
      enddo
      do k=1,ndat/2
         pp=exp(l(0:255,k)-maxval(l(0:255,k)))
         pp=pp/sum(pp)
         do a=0,15
            ex(idata(2*k-1))=ex(idata(2*k-1))+sum(pp(16*a:16*a+15))*d(a,idata(2*k-1))
            ex(idata(2*k))=ex(idata(2*k))+sum(pp(a:255:16))*d(a,idata(2*k))
         enddo
      enddo
    end subroutine expect

    subroutine fine(ex,q,dfe,dde)
! The frequency and drift errors left in the expected amplitudes ex of a frame, to 0.01 Hz, and
! the power q of their sum once those are taken out.
      complex, intent(in) :: ex(DUB2_NSYMMAX)
      real, intent(out) :: q,dfe,dde
      complex u
      real dfh,ddr,x,tt,q1
      integer jf,jd,n
      q=-1.
      dfe=0.
      dde=0.
      do jf=-12,12
         dfh=0.01*jf*(15.0/ntrperiod)
         do jd=-8,8
            ddr=0.0625*jd*DSTEP*df/((nsym-1)*ts)
            u=0.
            do n=1,nsym
               tt=(n-1)*ts
               x=-8.0*atan(1.0)*(dfh*tt+0.5*ddr*(tt-0.5*nsym*ts)**2)
               u=u+ex(n)*cmplx(cos(x),sin(x))
            enddo
            q1=real(u)**2+aimag(u)**2
            if(q1.gt.q) then
               q=q1
               dfe=dfh
               dde=ddr
            endif
         enddo
      enddo
    end subroutine fine

      subroutine neighbours(n1,dn,v,nv)
! The amplitudes symbol n1 may have had: its pilot tone, or its NK strongest; none outside the frame.
        integer, intent(in) :: n1
        complex, intent(in) :: dn(0:15,DUB2_NSYMMAX)
        complex, intent(out) :: v(NKPAIR)
        integer, intent(out) :: nv
        integer i,jj(1)
        logical lused(0:15)
        v=0.
        nv=1
        if(n1.lt.1 .or. n1.gt.nsym .or. npairl.le.2) return
        do i=1,npil
           if(ipilot(i,nvar).eq.n1) then
              v(1)=dn(ptone(i,nvar),n1)
              return
           endif
        enddo
        lused=.false.
        nv=NKPAIR
        do i=1,NKPAIR
           jj=maxloc(abs(dn(:,n1)),mask=.not.lused)
           lused(jj(1)-1)=.true.
           v(i)=dn(jj(1)-1,n1)
        enddo
      end subroutine neighbours

      pure real(8) function bi0(xx)
! Modified Bessel function I0 (Abramowitz and Stegun 9.8.1-2); the argument is capped, far above any real signal
        real, intent(in) :: xx
        real(8) y,ax
        ax=min(dble(xx),600.d0)
        if(ax.lt.3.75d0) then
           y=(ax/3.75d0)**2
           bi0=1.d0+y*(3.5156229d0+y*(3.0899424d0+y*(1.2067492d0+y*(0.2659732d0+y*(0.0360768d0+y*0.0045813d0)))))
        else
           y=3.75d0/ax
           bi0=(exp(ax)/sqrt(ax))*(0.39894228d0+y*(0.01328592d0+y*(0.00225319d0+y*(-0.00157565d0+y*(0.00916281d0  &
                +y*(-0.02057706d0+y*(0.02635537d0+y*(-0.01647633d0+y*0.00392377d0))))))))
        endif
      end function bi0

    subroutine fill_ll(im,b0,j0,id,ll)
! Log-likelihood of every code symbol of every data symbol, for one alignment.
      integer, intent(in) :: im,b0,j0,id
      real, intent(out) :: ll(0:DUB2_Q-1,DUB2_NMAX)
      integer k,t,j,io
      if(im.eq.NMODEL+NNN+1) then            !The frame network: all symbols at once
         call fill_nn3(b0,j0,id,ll)
         return
      endif
      do k=1,ndat
         j=j0+NSTEP*(idata(k)-1)
         io=b0+ioffs(idata(k),id)
         do t=0,nq-1
            if(im.le.NMODEL) then
               ll(t,k)=cell(im,io+stride*tmap(t,k,nf),j)
            else                             !(variant 3 has the cells of variant 1: the same networks)
               ll(t,k)=nncell(2*(merge(merge(1,nvar-2,nvar.eq.5),nvar,nvar.ge.3)-1)+im-NMODEL,  &
                    io+stride*tmap(t,k,nf),j)
            endif
         enddo
      enddo
    end subroutine fill_ll

    subroutine to_dens(ll,im)
! In place: log-likelihoods of model im -> information density in bits.
      real, intent(inout) :: ll(0:DUB2_Q-1,DUB2_NMAX)
      integer, intent(in) :: im
      integer k
      real emax,cap,frac
! What a cell says above a ceiling counts for very little (0.5%: enough to keep the order).  The density assumes one tone per
! symbol; a second station's tone in the same symbol, when it is the stronger of the two,
! would otherwise put this station's own tone tens of bits below zero - and with fading each
! of two stations is the stronger in some symbols, so that neither could be decoded.  With
! the ceiling two strong tones in a symbol are about equally likely (9 bits each, not 10).
! The ceiling is LLCAP, or for a very strong signal a fraction of its own level, so that the
! side lobes of its tone (2% of its power one bin away) stay far below the tone itself: a
! cell within 13 dB of the strongest counts as "also a tone", anything weaker does not.
      frac=0.22                              !13 dB where the log-likelihood goes as the amplitude ...
      if(im.ge.2 .and. im.le.NMODEL) frac=0.05   !... and where it goes as the power
      do k=1,ndat
         cap=max(LLCAP,frac*maxval(ll(0:nq-1,k)))
         where(ll(0:nq-1,k).gt.cap) ll(0:nq-1,k)=cap + 0.005*(ll(0:nq-1,k)-cap)
         emax=maxval(ll(0:nq-1,k))
         ll(0:nq-1,k)=(ll(0:nq-1,k) - emax - log(sum(exp(ll(0:nq-1,k)-emax))/nq))/LN2
      enddo
    end subroutine to_dens

    subroutine try(d,tau1,nbudget,apn1,apval1,bits,ok1,lpk,nrnd)
! Soft decode; on success the 80 message bits are in bits (check bits verified).
      real, intent(in) :: d(0:DUB2_Q-1,DUB2_NMAX),tau1
      integer, intent(in) :: nbudget
      integer(c_int), intent(in) :: apn1(DUB2_K),apval1(MAXT,DUB2_K)
      integer, intent(out) :: bits(80)
      logical, intent(out) :: ok1
      logical, intent(in), optional :: lpk   !d holds pairs of symbols already (fill_pairs)
      integer, intent(in), optional :: nrnd  !Information sets drawn at random after the search (fill_coh)
      integer nr1
      logical lp
      integer(c_int) :: msg(DUB2_K),iok
      real(c_float) :: metric
      integer chk(80),i,n
      integer k,ncr,nb,c,t
      real d1,d2
      real(c_float) :: dpack(0:255,50),dpack64(0:63,29)
      ok1=.false.
! Several stations on one frequency: every symbol then has several strong tones, and the
! decoder has to try their combinations - any eight symbols that belong to one station give
! its codeword.  Seen by a second tone worth 5 bits or more in half of the symbols; the
! search (not the quick first pass) is then given twenty times the work, MAXBOOST times per
! period at most - and only when some band one signal wide holds more power than noise does
! (crowd_z, set in blur_put): in the wide submodes noise alone passes the test of the tones.
      nb=abs(nbudget)
      lp=.false.
      if(present(lpk)) lp=lpk
      ncr=0
      do k=1,ndat
         if(lp) exit
         d1=maxval(d(0:nq-1,k))
         d2=maxval(d(0:nq-1,k),mask=d(0:nq-1,k).lt.d1)
         if(d2.ge.5.0) ncr=ncr+1
      enddo
      if(2*ncr.ge.ndat .and. nbudget.ge.20000 .and. nboost.lt.MAXBOOST .and. .not.blur_on .and.  &
           (deep_k.gt.1 .or. crowd_z.ge.crowdthr)) then      !(deep pass and shadows)
!$omp atomic
         nboost=nboost+1
         nb=20*nbudget
      endif
      if(nvar.ge.6) then                     !Two data symbols make a code symbol: their densities add
         do k=1,ndat/2
            do c=0,255
               t=tmap(c,k,2)
               dpack(c,k)=d(t/16,2*k-1) + d(iand(t,15),2*k)
               if(lp) dpack(c,k)=d(t,k)
            enddo
         enddo
         call dub2_dec(dpack,nvar,tau1,nb,apn1,apval1,msg,metric,iok)
      else if(nq.eq.DUB2_Q) then
         call dub2_dec(d,nvar,tau1,nb,apn1,apval1,msg,metric,iok)
      else                                   !The codec wants the densities of its own alphabet side by side
         if(nq.eq.64) then
            dpack64(:,1:ndat)=d(0:63,1:ndat)
            nr1=0
            if(present(nrnd)) nr1=nrnd
            call dub2_decr(dpack64,nvar,tau1,nb,nr1,apn1,apval1,msg,metric,iok)
         else
            dpack(0:nq-1,1:ndat)=d(0:nq-1,1:ndat)
            call dub2_dec(dpack,nvar,tau1,nb,apn1,apval1,msg,metric,iok)
         endif
      endif
      if(ldebug2 .and. nb.ge.20000 .and. .not.lp) write(0,'(a,f7.1,a,f7.1,a,f7.1,a,i8)') 'dub2 try: best',metric,' of',  &
           sum(maxval(d(0:nq-1,1:ndat),1)),' tau',tau1,' budget',nb
      if(iok.eq.0) return
      do i=1,80/mb
         do n=1,mb
            bits(mb*(i-1)+n)=iand(ishft(msg(i),n-mb),1)
         enddo
      enddo
      chk=bits
      call check2(chk)
      if(mb.eq.6) bits(79:80)=chk(79:80)      !13 symbols of 6 bits: the 78 payload bits alone
      ok1=all(chk(79:80).eq.bits(79:80))
    end subroutine try

    subroutine second_look(b0,j0,id)
! DUB-HF: a second station at the alignment of the one just decoded (in bits).  Two stations
! less than a step of the search apart - on one frequency, 50 ms between their starts - are one
! candidate, and each model reads one of them there: the pair model the first (132 bits), the
! network the second (106 bits, the first 93).  Erasing the first then takes the cells of the
! second with it, and the search had it again only with seconds to spare (17 of 20 in the
! budget).  So when a third of the symbols have their strongest tone elsewhere than the decoded
! message says, the pair model and the network are asked once more, the decoded message ruled
! out: its pair of tones, or its tone, in every symbol says nothing (0 bits: the second station
! has the same tone in two or three symbols, and a tone ruled out there would rule it out too).
      integer, intent(in) :: b0,j0,id
      real d(0:DUB2_Q-1,DUB2_NMAX),d2(0:DUB2_Q-1,DUB2_NMAX),d3(0:DUB2_Q-1,DUB2_NMAX),dc(0:DUB2_Q-1,DUB2_NMAX,2)
      logical lc2
      integer it1(DUB2_NSYMMAX),b1s(80),k,n,jj(1),i,im2
      character(len=77) :: c77
      logical ok2
      b1s=bits
      do i=1,77
         c77(i:i)=char(48+bits(i))
      enddo
      call dub2_gen(c77,bits(78),nvar,it1)
      call fill_ll(1,b0,j0,id,d)
      n=0
      do k=1,ndat
         jj=maxloc(d(0:nq-1,k))
         if(jj(1)-1.ne.it1(idata(k))) n=n+1
      enddo
      if(ldebug2) write(0,'(a,i3,a,i3)') 'dub2 second look: other tone strongest in',n,' of',ndat
      if(3*n.lt.ndat) return
! (dub34: and when the two start together, each has its own phase - see fill_pairs, 5)
      lc2=.false.
      do im2=1,4
         if(im2.ge.3) then
            if(impair.eq.0 .or. nocoh) exit
            if(im2.eq.3) call fill_pairs(b0,j0,id,d,d2,d3,dc,lc2)
            if(.not.lc2) exit
            call try(dc(:,:,im2-2),taupair,20000,noap,apval(:,:,1),bloc,ok2,.true.)
            if(ok2) ok2=any(bloc(1:78).ne.b1s(1:78))
         else if(im2.eq.1) then
            if(impair.eq.0) cycle
            call fill_pairs(b0,j0,id,d)
            do k=1,ndat/2
               d(16*it1(idata(2*k-1))+it1(idata(2*k)),k)=0.
            enddo
            call try(d,taupair,20000,noap,apval(:,:,1),bloc,ok2,.true.)
         else
            call fill_ll(NMODEL+NNN+1,b0,j0,id,d)
            call to_dens(d,NMODEL+NNN+1)
            do k=1,ndat
               d(it1(idata(k)),k)=0.
            enddo
            call try(d,TAU,20000,noap,apval(:,:,1),bloc,ok2)
         endif
         if(ldebug2) write(0,'(a,i2,a,l2)') 'dub2 second look: model',im2,' ok',ok2
         if(.not.ok2) cycle
         bits=bloc
         call emit(0,1,b0,j0,id)
         exit
      enddo
      bits=b1s
    end subroutine second_look

    subroutine emit(idec1,nused1,b0,j0,id)
! Record the message in bits as a decode found at alignment (b0,j0,id).
      integer, intent(in) :: idec1,nused1,b0,j0,id
      character(len=77) :: c77
      integer i
      do i=1,77
         c77(i:i)=char(48+bits(i))
      enddo
      if(ndec.ge.maxdec-1 .or. any(c77s(1:ndec).eq.c77)) return   !Keep room for an expected message
      ndec=ndec+1
      c77s(ndec)=c77
      iflags(ndec)=bits(78)
      idecs(ndec)=idec1
      nuseds(ndec)=nused1
      dts(ndec)=j0*hop/12000.0 - tnom
      f0s(ndec)=(ia+b0)*df
      eb(ndec)=b0
      ej(ndec)=j0
      ed(ndec)=id
      call dub2_gen(c77,bits(78),nvar,itone)
      snrs(ndec)=snr_of(itone,b0,j0,id)
    end subroutine emit

    logical function aptype(b,ih)
! A word found assuming the first callsign is a decode only if it is a message of that kind: in
! another kind (free text, telemetry) the same 29 bits are not a callsign, and it is noise that
! put them there (60 s, noise, AP: 1 of 200 periods gave free text with these bits; standard
! messages and those with /P or /R are one kind here).
      integer, intent(in) :: b(*),ih
      integer n,m
      n=4*b(75)+2*b(76)+b(77)
      read(apc77(ih)(75:77),'(b3)') m
      aptype=n.eq.m .or. (min(n,m).ge.1 .and. max(n,m).le.2)
    end function aptype

    real function snr_of(itone,b0,j0,id)
! SNR in 2500 Hz from the cells of the tones of a decoded frame.
! There are NSTEP spectra per symbol, so even the best one straddles two symbols, by up
! to 1/(2*NSTEP) of a symbol, and a spectrum that covers a fraction f of a symbol holds
! f**2 of its energy.  For the two spectra either side of the true alignment the
! fractions add up to 2-1/NSTEP, which gives the whole energy from what the two hold.
      integer, intent(in) :: itone(*),b0,j0,id
      integer i,b,j,dj
      real gam(-1:1),g
      gam=0.
      do dj=-1,1
         do i=1,nsym
            b=max(0,min(nb-1,b0+stride*itone(i)+ioffs(i,id)))
            j=j0+NSTEP*(i-1)+dj
            if(j.lt.0 .or. j.gt.nfr-1) cycle
            if(nvar.eq.6 .and. allocated(s0)) then    !(DUB-HF: the spectra before skirts and erasing)
               gam(dj)=gam(dj) + s0(b,j) + s0(max(b-PAD,0),j) + s0(min(b+PAD,nb-1),j) - 3.0
            else
               gam(dj)=gam(dj) + s(b,j) + s(max(b-PAD,0),j) + s(min(b+PAD,nb-1),j) - 3.0
            endif
         enddo
      enddo
      g=max(gam(0),0.)
      g=max(g,((sqrt(g)+sqrt(max(gam(-1),gam(1),0.)))/(2.0-1.0/NSTEP))**2)
      snr_of=10.0*log10(max(g/nsym,0.01)/(2500.0*ts))
    end function snr_of

    real function nncell(inet,i0,j)
! The same from the neural network inet: it looks at the nine cells around the bin.
      integer, intent(in) :: inet,i0,j
      real x(9)
      integer k
      do k=1,9
         x(k)=sqrt(s(max(0,min(nb-1,i0+k-5)),j))
      enddo
      nncell=dub2_nn_ll(inet,x)
    end function nncell

    real function cell(im,i0,j)
! Log-likelihood ratio "a tone is centred on bin i0 at time step j" vs noise, model im.
      integer, intent(in) :: im,i0,j
      integer i
      i=max(0,min(nb-1,i0))
      if(im.eq.1) then
         cell=logi0(2.0*sqrt(gs*gmod(1)*s(i,j)))
      else
         cell=cw0(im)*s(i,j)
         if(cw1(im).gt.0.0) then
            if(i.ge.PAD) cell=cell + cw1(im)*s(i-PAD,j)
            if(i+PAD.le.nb-1) cell=cell + cw1(im)*s(i+PAD,j)
         endif
      endif
      cell=deep_k*cell                       !s is the mean of deep_k periods
! (the blurred pass of submode B: its weighted mean is of cells that fade, and they say less than
! as many periods of a steady tone - spread 20 Hz at 30 s, -21.9 dB, 16 files: 10 decoded as it
! was, 13 with 0.35-0.6 of it, 10 with 0.8, 3 with 1.5; 10, 5 and 2 Hz: 12 for 11, 11 and 8 as before)
! (and of A since dub37, which holds spreads of tens of symbol rates at its long periods)
      if(blur_on .and. nvar.eq.5) cell=blursc_now*cell
    end function cell

  end subroutine dub2_rx

end module dub2
