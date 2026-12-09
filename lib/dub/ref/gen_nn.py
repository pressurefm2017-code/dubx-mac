"""Writes lib/dub/dub2_nn.f90 (weights of the neural tone likelihood as Fortran data)
from dub2_nn_weights.txt.   usage: python gen_nn.py"""
from pathlib import Path

here = Path(__file__).parent
rows = [l.split() for l in (here / "dub2_nn_weights.txt").read_text().splitlines() if l.strip() and l[0] != "#"]
assert rows[0] == ["db"] + [str(i) for i in range(-4, 5)], "the Fortran code assumes offsets -4..4"
nets, i = [], 1
while i < len(rows):
    head = rows[i]
    assert head[0] == "net" and head[3:] == ["9", "16", "8", "1"], head
    i += 1
    layers = []
    for n_in, n_out in ((9, 16), (16, 8), (8, 1)):
        w = [[float(x) for x in rows[i + r]] for r in range(n_out)]
        assert all(len(r) == n_in for r in w)
        c = [float(x) for x in rows[i + n_out]]
        assert len(c) == n_out
        layers.append((w, c))
        i += n_out + 1
    nets.append((head[1], head[2], layers))
assert [(a, b) for a, b, _ in nets] == [("23", "lo"), ("23", "hi"), ("46", "lo"), ("46", "hi")]


def data(vals):
    s = [f"{v:.8g}" for v in vals]
    lines = [", ".join(s[k:k + 6]) for k in range(0, len(s), 6)]
    return ", &\n       ".join(lines)


def flat(layer, what):
    out = []
    for _, _, layers in nets:
        w, c = layers[layer]
        if what == "w":                       # Fortran order: first index (output) fastest
            out += [w[o][k] for k in range(len(w[0])) for o in range(len(w))]
        else:
            out += c
    return out


src = f"""module dub2_nn
! Neural tone likelihood for the DUB2 receiver: weights written by lib/dub/ref/gen_nn.py
! from ref/dub2_nn_weights.txt (trained by ref/dub2_nn.py).  Do not edit by hand.
!
! Input of a cell: x(k) = sqrt(S(b+k-5, j)), k = 1..9, S = noise-normalised spectrogram.
! Output: natural-log likelihood ratio "a tone is centred on the cell" against noise.
! Networks: 1, 2 = 23-symbol frame, small / large Doppler spread; 3, 4 = 46-symbol frame.
  implicit none
  private
  public :: dub2_nn_ll
  integer, parameter :: NNET={len(nets)}
  real, parameter :: w1(16,9,NNET)=reshape([ &
       {data(flat(0, 'w'))}],[16,9,NNET])
  real, parameter :: c1(16,NNET)=reshape([ &
       {data(flat(0, 'c'))}],[16,NNET])
  real, parameter :: w2(8,16,NNET)=reshape([ &
       {data(flat(1, 'w'))}],[8,16,NNET])
  real, parameter :: c2(8,NNET)=reshape([ &
       {data(flat(1, 'c'))}],[8,NNET])
  real, parameter :: w3(8,NNET)=reshape([ &
       {data(flat(2, 'w'))}],[8,NNET])
  real, parameter :: c3(NNET)=[ &
       {data(flat(2, 'c'))}]

contains

  pure real function dub2_nn_ll(inet,x)
    integer, intent(in) :: inet
    real, intent(in) :: x(9)
    real h1(16),h2(8)
    h1=max(0.0,matmul(w1(:,:,inet),x) + c1(:,inet))
    h2=max(0.0,matmul(w2(:,:,inet),h1) + c2(:,inet))
    dub2_nn_ll=dot_product(w3(:,inet),h2) + c3(inet)
  end function dub2_nn_ll

end module dub2_nn
"""
(here.parent / "dub2_nn.f90").write_text(src, newline="\n")
print("wrote", here.parent / "dub2_nn.f90")
