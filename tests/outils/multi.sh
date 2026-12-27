cd /tmp/img; F=/home/user/openfatx/fatxtool; C=/home/user/openfatx/build/coupure
while read n sz sec k spc seed ops cuts; do
 truncate -s 0 $n; truncate -s $sz $n; $F -s $sec $n format $k $spc
 echo "== $n $sz $sec $k $spc graine $seed : $(bash /tmp/gw.sh $n $sec $seed $ops | head -${H:-2} | tr '\n' ' ' | cut -c1-330)"
 $F -s $sec out.img check | tail -1; timeout 100 $C $n $sec out $cuts $seed | tail -3
done
