#!/bin/sh

mico_log()
{
    logger -t "MICOCOUNTRY"$0 -p 3 "$*"
}

drv_config_write()
{
    local _ccode=$1
    local _regrev
    local _config_file="/data/wifi/config.txt"

    mico_log "Update wifi config file: $_config_file"

    if [ -z "$_ccode" ]; then
        mico_log "The country code is null"
        return
    fi

    if [ "$_ccode" == "CN" ]; then
        _regrev=38
    elif [ "$_ccode" == "TW" ]; then
        _regrev=0
    else
        mico_log "The country code is invalid"
        return
    fi

    /bin/config_update.sh $_config_file ccode=$_ccode
    /bin/config_update.sh $_config_file regrev=$_regrev

    # board_id 0: s12a一代 2： s12a二代 4 ： s12c marvell 6 s12c Broadcom
    board_id=`fw_env -g board_id`

    if [ $board_id -eq 4 ] || [ $board_id -eq 8 ]
    then
        mico_log "the borad wifi is Marvell"
        mac_wifi=$(micocfg_mac)

        mlan=`lsmod | grep mlan`
        sd8xxx=`lsmod | grep sd8xxx`
        /etc/init.d/wireless stop
        ifconfig wlan0 down
        if [ "$sd8xxx" != "" ]; then
            rmmod sd8xxx.ko
        fi
        if [ "$mlan" != "" ]; then
            rmmod mlan.ko
        fi

        insmod mlan.ko
        insmod sd8xxx.ko "drv_mode=3 cfg80211_wext=0xf cal_data_cfg=mrvl/WlanCalData_ext.conf fw_name=mrvl/sdsd8977_combo_v2.bin
        sta_name=wlan mac_addr=$mac_wifi reg_alpha2=$_ccode drvdbg=0x800B7 ps_mode=2 auto_ds=2"
        sleep 10s
        ifconfig wlan0 up
        sleep 2s
        /etc/init.d/wireless start
    else
        mico_log "the borad wifi is BCM"
        ifconfig wlan0 down
        ifconfig wlan0 up
    fi
}

mico_log "set country code wifi:$1"

drv_config_write "$1" 1>/dev/null 2>/dev/null

echo "success"
exit 0;



