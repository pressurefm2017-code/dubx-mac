module dub_host_support
  use dub_decode, only: dub_decoder,dub_options
  use dub_callers, only: DUB_MAX_CALLERS,dub_load_callers,dub_save_callers
  use types, only: q3list
  use prog_args, only: data_dir,temp_dir
  implicit none
  private
  public :: load_dub_history,save_dub_history,write_dub_curves,write_dub_diagnostic
contains
  subroutine load_dub_history(decoder,status)
    class(dub_decoder), intent(inout) :: decoder
    integer, intent(out) :: status
    type(q3list) :: callers(DUB_MAX_CALLERS)
    integer :: count
    call dub_load_callers(trim(data_dir)//'/tsil.dub',callers,count,status)
    call decoder%set_callers(callers,count)
  end subroutine

  subroutine save_dub_history(decoder,load_status)
    class(dub_decoder), intent(in) :: decoder
    integer, intent(in) :: load_status
    type(q3list) :: callers(DUB_MAX_CALLERS)
    integer :: count,status
    if(load_status/=0) return
    call decoder%get_callers(callers,count)
    call dub_save_callers(trim(data_dir)//'/tsil.dub',callers,count,status)
  end subroutine

  subroutine write_dub_diagnostic(line)
    character(len=*), intent(in) :: line
    integer :: unit,status
    open(newunit=unit,file=trim(data_dir)//'/dub_decodes.txt',status='unknown',position='append',iostat=status)
    if(status/=0) return
    write(unit,'(a)') trim(line)
    close(unit)
  end subroutine

  subroutine write_dub_curves(decoder,options)
    class(dub_decoder), intent(in) :: decoder
    type(dub_options), intent(in) :: options
    real, allocatable :: current(:),average(:)
    real :: df,dt,y0,y0_average,g_average,empty_current(0),empty_average(0)
    integer :: even_count,odd_count,count,i1,i2,i,unit,status,active_count
    call decoder%get_curves(even_count,odd_count,df,dt,empty_current,empty_average,count)
    if(count<=0.or.df<=0) return
    allocate(current(count),average(count))
    call decoder%get_curves(even_count,odd_count,df,dt,current,average,count,active_count)
    i1=max(1,nint(options%low_frequency/df))
    i2=min(count,int(options%high_frequency/df))
    if(i2<i1) return
    y0=minval(current(i1:i2))
    y0_average=minval(average(i1:i2))
    g_average=0
    if(active_count>=2) g_average=0.4
    open(newunit=unit,file=trim(temp_dir)//'/red.dat',status='replace',iostat=status)
    if(status/=0) return
    write(unit,1000) dt,g_average*minval(average),g_average*maxval(average)
    do i=i1,i2
       write(unit,1000) i*df,g_average*(average(i)-y0_average),0.4*(current(i)-y0)
    enddo
1000 format(f10.3,2f15.6)
    close(unit)
  end subroutine
end module dub_host_support
